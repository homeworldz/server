package webaccount

import (
	"context"
	"crypto/subtle"
	"database/sql"
	"errors"
	"fmt"
	"time"

	"github.com/homeworldz/server/grid/internal/restored"
)

// ErrHeld indicates a registration under a former resident's name that nothing
// has yet shown to be theirs or somebody else's.
var ErrHeld = errors.New("registration is held")

// ErrResidentHasAccount indicates a resident's id that is somebody's account.
var ErrResidentHasAccount = errors.New("the resident already has an account")

// Hold is why a registration is held, and how its holder can show who they are.
type Hold struct {
	Grid string
	// OldEmail is the address that grid had for them, if any, and Code what to
	// send there. Neither is for whoever is registering to see.
	OldEmail string
	Code     string
}

// HeldRegistration is one waiting to be decided.
type HeldRegistration struct {
	Userid     string
	ResidentID string
	Resident   string
	Grid       string
	HasEmail   bool
	Since      time.Time
}

// residentNamed finds a former resident by any spelling of their name. One who
// has taken up their id here is no longer waited for.
func residentNamed(ctx context.Context, tx *sql.Tx, displayName string) (id, grid, email string, err error) {
	var address sql.NullString
	err = tx.QueryRowContext(ctx, `
		SELECT r.id, r.grid, e.email FROM former_residents r
		LEFT JOIN former_resident_emails e ON e.resident_id = r.id
		WHERE r.name_key = $1
		  AND NOT EXISTS (SELECT 1 FROM users u WHERE u.id = r.id AND u.kind <> 'restored')
		ORDER BY e.email IS NULL, r.id LIMIT 1`, restored.NameKey(displayName)).Scan(&id, &grid, &address)
	if errors.Is(err, sql.ErrNoRows) {
		return "", "", "", nil
	}
	if err != nil {
		return "", "", "", fmt.Errorf("compare with former residents: %w", err)
	}
	return id, grid, address.String, nil
}

// hold keeps a new account from being finished if its name was a resident's.
func hold(ctx context.Context, tx *sql.Tx, userID, displayName string) (*Hold, error) {
	resident, grid, email, err := residentNamed(ctx, tx, displayName)
	if err != nil || resident == "" {
		return nil, err
	}
	held := &Hold{Grid: grid, OldEmail: email}
	var codeHash []byte
	if email != "" {
		if held.Code, err = newConfirmationCode(); err != nil {
			return nil, err
		}
		codeHash = hashCode(held.Code)
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO held_registrations (user_id, resident_id, code_hash) VALUES ($1, $2, $3)`,
		userID, resident, codeHash); err != nil {
		return nil, fmt.Errorf("hold registration: %w", err)
	}
	return held, nil
}

// releaseHeld lets a held registration go on if residentCode is the one sent to
// the resident's old address, and returns the id the account now has. The caller
// has already matched the code sent to the new address, so the same person has
// shown they read both.
func releaseHeld(ctx context.Context, tx *sql.Tx, userID, residentCode string) (string, error) {
	var resident string
	var codeHash []byte
	err := tx.QueryRowContext(ctx, `
		SELECT resident_id, code_hash FROM held_registrations WHERE user_id = $1 FOR UPDATE`, userID).
		Scan(&resident, &codeHash)
	if errors.Is(err, sql.ErrNoRows) {
		return userID, nil
	}
	if err != nil {
		return "", fmt.Errorf("find held registration: %w", err)
	}
	if len(codeHash) == 0 || subtle.ConstantTimeCompare(codeHash, hashCode(residentCode)) != 1 {
		return "", ErrHeld
	}
	return resident, becomeResident(ctx, tx, userID, resident)
}

// becomeResident gives an unfinished account the id the person had on the closed
// grid, in place of whatever stood for them here. What names them as creator is
// then theirs without being touched.
func becomeResident(ctx context.Context, tx *sql.Tx, userID, residentID string) error {
	var kind string
	err := tx.QueryRowContext(ctx, "SELECT kind FROM users WHERE id = $1 FOR UPDATE", residentID).Scan(&kind)
	exists := err == nil
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return fmt.Errorf("find the resident's account: %w", err)
	}
	if exists && kind != "restored" {
		return ErrResidentHasAccount
	}
	if !exists {
		if _, err := tx.ExecContext(ctx, `
			INSERT INTO users (id, username, kind) VALUES ($1, $2, 'restored')`, residentID, residentID); err != nil {
			return fmt.Errorf("make the resident's account: %w", err)
		}
	}
	var username, displayName, email string
	var createdAt time.Time
	if err := tx.QueryRowContext(ctx, `
		SELECT username, display_name, email, created_at FROM users
		WHERE id = $1 AND verified_at IS NULL FOR UPDATE`, userID).
		Scan(&username, &displayName, &email, &createdAt); err != nil {
		return fmt.Errorf("read the registration: %w", err)
	}
	for _, step := range []string{
		"UPDATE account_verifications SET user_id = $2 WHERE user_id = $1",
		"UPDATE event_log SET user_id = $2 WHERE user_id = $1",
		// With it goes the hold.
		"DELETE FROM users WHERE id = $1 AND $2::uuid IS NOT NULL",
	} {
		if _, err := tx.ExecContext(ctx, step, userID, residentID); err != nil {
			return fmt.Errorf("move the registration: %w", err)
		}
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE users SET username = $2, display_name = $3, email = $4, created_at = $5, kind = 'default'
		WHERE id = $1`, residentID, username, displayName, email, createdAt); err != nil {
		return fmt.Errorf("take up the resident's account: %w", err)
	}
	if _, err := tx.ExecContext(ctx, "DELETE FROM restored_creators WHERE user_id = $1", residentID); err != nil {
		return fmt.Errorf("forget the stand-in: %w", err)
	}
	return nil
}

// Held lists the registrations waiting to be decided, oldest first.
func (s *PostgresStore) Held(ctx context.Context) ([]HeldRegistration, error) {
	rows, err := s.db.QueryContext(ctx, `
		SELECT u.username, r.id, r.name, r.grid, h.code_hash IS NOT NULL, h.created_at
		FROM held_registrations h JOIN users u ON u.id = h.user_id
		JOIN former_residents r ON r.id = h.resident_id ORDER BY h.created_at`)
	if err != nil {
		return nil, fmt.Errorf("list held registrations: %w", err)
	}
	defer rows.Close()
	var list []HeldRegistration
	for rows.Next() {
		var held HeldRegistration
		if err := rows.Scan(&held.Userid, &held.ResidentID, &held.Resident, &held.Grid,
			&held.HasEmail, &held.Since); err != nil {
			return nil, fmt.Errorf("scan held registration: %w", err)
		}
		list = append(list, held)
	}
	return list, rows.Err()
}

// Decisions an operator can make about a held registration.
const (
	DecideSame   = "same"
	DecideNew    = "new"
	DecideRefuse = "refuse"
)

// DecideHeld settles a held registration. They still finish it with the code
// sent to their own address, which may have to be sent again.
func (s *PostgresStore) DecideHeld(ctx context.Context, userid, decision string) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin deciding: %w", err)
	}
	defer tx.Rollback() //nolint:errcheck // no-op after Commit
	var userID, resident string
	err = tx.QueryRowContext(ctx, `
		SELECT h.user_id, h.resident_id FROM held_registrations h JOIN users u ON u.id = h.user_id
		WHERE u.username = $1 FOR UPDATE OF h`, userid).Scan(&userID, &resident)
	if errors.Is(err, sql.ErrNoRows) {
		return ErrNotFound
	}
	if err != nil {
		return fmt.Errorf("find held registration: %w", err)
	}
	switch decision {
	case DecideSame:
		err = becomeResident(ctx, tx, userID, resident)
	case DecideNew:
		_, err = tx.ExecContext(ctx, "DELETE FROM held_registrations WHERE user_id = $1", userID)
	case DecideRefuse:
		_, err = tx.ExecContext(ctx, "DELETE FROM users WHERE id = $1 AND verified_at IS NULL", userID)
	default:
		err = fmt.Errorf("%q is not %s, %s or %s", decision, DecideSame, DecideNew, DecideRefuse)
	}
	if err != nil {
		return err
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit decision: %w", err)
	}
	return nil
}
