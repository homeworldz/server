// Package friends keeps who is friends with whom, and the offers of friendship
// that have not been answered.
package friends

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"strings"
	"time"
)

// What one friend lets another do, in the viewer's bits.
const (
	RightSeeOnline = 1
	RightSeeOnMap  = 2
)

// SettleRights is what is kept of the rights asked for, given what they were.
// Someone seen on the map is seen online, so the map alone means one of two
// things: it was just allowed, and brings the other with it, or being seen
// online was just refused, and takes the map with it. A right that would do
// nothing here is not kept as granted.
func SettleRights(before, asked int) int {
	asked &= RightSeeOnline | RightSeeOnMap
	if asked != RightSeeOnMap {
		return asked
	}
	if before&RightSeeOnMap != 0 {
		return 0
	}
	return RightSeeOnMap | RightSeeOnline
}

var (
	// ErrNoOffer reports an answer to an offer nobody made.
	ErrNoOffer = errors.New("friendship was not offered")
	// ErrNotFriends reports a change to a friendship that does not exist.
	ErrNotFriends = errors.New("users are not friends")
	// ErrAlreadyFriends reports an offer between two who are friends.
	ErrAlreadyFriends = errors.New("users are already friends")
)

// Friend is one entry of a user's list.
type Friend struct {
	UserID string
	// RightsGiven is what the list's owner lets the friend do; RightsHeld
	// is what the friend lets the list's owner do.
	RightsGiven int
	RightsHeld  int
}

type Offer struct {
	FromUserID string
	Message    string
	OfferedAt  time.Time
}

type Store interface {
	List(ctx context.Context, userID string) ([]Friend, error)
	Offer(ctx context.Context, fromUserID, toUserID, message string) error
	// Offers lists what is unanswered for a user, oldest first: all of it,
	// or only what their viewer has not been given.
	Offers(ctx context.Context, toUserID string, all bool) ([]Offer, error)
	MarkShown(ctx context.Context, fromUserID, toUserID string) error
	// Accept makes the two friends, given that fromUserID offered.
	Accept(ctx context.Context, userID, fromUserID string) error
	Decline(ctx context.Context, userID, fromUserID string) error
	Remove(ctx context.Context, userID, friendID string) error
	// SetRights keeps what SettleRights makes of the rights asked for, and
	// answers with what they were and what they are.
	SetRights(ctx context.Context, userID, friendID string, asked int) (before, after int, err error)
}

// Lister is the part of a Store that Hides needs.
type Lister interface {
	List(ctx context.Context, userID string) ([]Friend, error)
}

// Hides says whether a user is a friend of another and does not let them see
// when they are online. Someone who is no friend has not chosen, and does not.
func Hides(ctx context.Context, store Lister, userID, fromUserID string) (bool, error) {
	list, err := store.List(ctx, fromUserID)
	if err != nil {
		return false, err
	}
	for _, friend := range list {
		if strings.EqualFold(friend.UserID, userID) {
			return friend.RightsHeld&RightSeeOnline == 0, nil
		}
	}
	return false, nil
}

type PostgresStore struct{ db *sql.DB }

func NewPostgresStore(db *sql.DB) *PostgresStore { return &PostgresStore{db: db} }

func (s *PostgresStore) List(ctx context.Context, userID string) ([]Friend, error) {
	// Joined to users so that a friend whose account has gone is not listed.
	rows, err := s.db.QueryContext(ctx, `
        SELECT mine.friend_id, mine.rights_given, theirs.rights_given
        FROM friendships mine
        JOIN friendships theirs ON theirs.user_id = mine.friend_id AND theirs.friend_id = mine.user_id
        JOIN users ON users.id = mine.friend_id
        WHERE mine.user_id = $1 ORDER BY mine.created_at, mine.friend_id`, userID)
	if err != nil {
		return nil, fmt.Errorf("list friends: %w", err)
	}
	defer rows.Close()
	list := make([]Friend, 0)
	for rows.Next() {
		var friend Friend
		if err := rows.Scan(&friend.UserID, &friend.RightsGiven, &friend.RightsHeld); err != nil {
			return nil, fmt.Errorf("scan friend: %w", err)
		}
		list = append(list, friend)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate friends: %w", err)
	}
	return list, nil
}

func (s *PostgresStore) Offer(ctx context.Context, fromUserID, toUserID, message string) error {
	// Offering again replaces the words and shows it again.
	result, err := s.db.ExecContext(ctx, `
        INSERT INTO friendship_offers (from_user_id, to_user_id, message)
        SELECT $1, $2, $3
        WHERE NOT EXISTS (SELECT 1 FROM friendships WHERE user_id = $1 AND friend_id = $2)
        ON CONFLICT (from_user_id, to_user_id)
        DO UPDATE SET message = EXCLUDED.message, offered_at = now(), shown_at = NULL`,
		fromUserID, toUserID, message)
	return changed(result, err, "offer friendship", ErrAlreadyFriends)
}

func (s *PostgresStore) Offers(ctx context.Context, toUserID string, all bool) ([]Offer, error) {
	rows, err := s.db.QueryContext(ctx, `
        SELECT from_user_id, message, offered_at FROM friendship_offers
        JOIN users ON users.id = from_user_id
        WHERE to_user_id = $1 AND ($2 OR shown_at IS NULL) ORDER BY offered_at`, toUserID, all)
	if err != nil {
		return nil, fmt.Errorf("list friendship offers: %w", err)
	}
	defer rows.Close()
	list := make([]Offer, 0)
	for rows.Next() {
		var offer Offer
		if err := rows.Scan(&offer.FromUserID, &offer.Message, &offer.OfferedAt); err != nil {
			return nil, fmt.Errorf("scan friendship offer: %w", err)
		}
		list = append(list, offer)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("iterate friendship offers: %w", err)
	}
	return list, nil
}

func (s *PostgresStore) MarkShown(ctx context.Context, fromUserID, toUserID string) error {
	if _, err := s.db.ExecContext(ctx, `
        UPDATE friendship_offers SET shown_at = now()
        WHERE from_user_id = $1 AND to_user_id = $2`, fromUserID, toUserID); err != nil {
		return fmt.Errorf("mark friendship offer shown: %w", err)
	}
	return nil
}

func (s *PostgresStore) Accept(ctx context.Context, userID, fromUserID string) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin friendship: %w", err)
	}
	defer func() { _ = tx.Rollback() }()
	result, err := tx.ExecContext(ctx,
		"DELETE FROM friendship_offers WHERE from_user_id = $1 AND to_user_id = $2", fromUserID, userID)
	if err := changed(result, err, "take friendship offer", ErrNoOffer); err != nil {
		return err
	}
	// One going the other way is answered by the same acceptance.
	if _, err := tx.ExecContext(ctx,
		"DELETE FROM friendship_offers WHERE from_user_id = $1 AND to_user_id = $2", userID, fromUserID); err != nil {
		return fmt.Errorf("drop crossing friendship offer: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
        INSERT INTO friendships (user_id, friend_id) VALUES ($1, $2), ($2, $1)
        ON CONFLICT DO NOTHING`, userID, fromUserID); err != nil {
		return fmt.Errorf("make friendship: %w", err)
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit friendship: %w", err)
	}
	return nil
}

func (s *PostgresStore) Decline(ctx context.Context, userID, fromUserID string) error {
	result, err := s.db.ExecContext(ctx,
		"DELETE FROM friendship_offers WHERE from_user_id = $1 AND to_user_id = $2", fromUserID, userID)
	return changed(result, err, "decline friendship", ErrNoOffer)
}

func (s *PostgresStore) Remove(ctx context.Context, userID, friendID string) error {
	result, err := s.db.ExecContext(ctx, `
        DELETE FROM friendships
        WHERE (user_id = $1 AND friend_id = $2) OR (user_id = $2 AND friend_id = $1)`, userID, friendID)
	return changed(result, err, "remove friendship", ErrNotFriends)
}

func (s *PostgresStore) SetRights(ctx context.Context, userID, friendID string, asked int) (before, after int, err error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return 0, 0, fmt.Errorf("begin friend rights: %w", err)
	}
	defer func() { _ = tx.Rollback() }()
	err = tx.QueryRowContext(ctx, `
        SELECT rights_given FROM friendships
        WHERE user_id = $1 AND friend_id = $2 FOR UPDATE`, userID, friendID).Scan(&before)
	if errors.Is(err, sql.ErrNoRows) {
		return 0, 0, ErrNotFriends
	}
	if err != nil {
		return 0, 0, fmt.Errorf("read friend rights: %w", err)
	}
	after = SettleRights(before, asked)
	if _, err := tx.ExecContext(ctx,
		"UPDATE friendships SET rights_given = $3 WHERE user_id = $1 AND friend_id = $2", userID, friendID, after); err != nil {
		return 0, 0, fmt.Errorf("set friend rights: %w", err)
	}
	if err := tx.Commit(); err != nil {
		return 0, 0, fmt.Errorf("commit friend rights: %w", err)
	}
	return before, after, nil
}

// changed turns a statement that touched no row into the error that means.
func changed(result sql.Result, err error, doing string, none error) error {
	if err != nil {
		return fmt.Errorf("%s: %w", doing, err)
	}
	count, err := result.RowsAffected()
	if err != nil {
		return fmt.Errorf("%s: %w", doing, err)
	}
	if count == 0 {
		return none
	}
	return nil
}
