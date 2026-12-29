// Package objectnames keeps the names scripts register past their region and
// the record of who has been where that says whether an object's owner can be
// confirmed (docs/adr/0041-object-messaging-and-names.md).
//
// A region is never trusted here beyond what it holds: it can place a name in
// itself, and release, move or describe the names already in it.
package objectnames

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"time"
)

// ErrNotFound reports that nobody holds a name.
var ErrNotFound = errors.New("object name is not registered")

// NameLimit is how many names one owner may hold.
const NameLimit = 256

// settled is how long a name must have been in a region before the region's
// own list, which may have been made before the name arrived, can remove it.
const settled = time.Minute

// abandoned is how long a region must have been offline before the names in
// it may be taken by objects elsewhere.
const abandoned = 24 * time.Hour

// The scopes kept here, as falcon/tools/homeworldz.json numbers them. An owner
// holds a name once in the grid scope, and once in each region in the nearby
// scope.
const (
	ScopeGrid   = 0
	ScopeNearby = 1
)

// Outcome is what became of a registration.
type Outcome int

const (
	Registered Outcome = iota
	InUse
	LimitReached
	UnknownOwner
)

// Name is a name and the script that holds it.
type Name struct {
	OwnerID   string
	Name      string
	ObjectID  string
	ScriptID  string
	OwnerOnly bool
	Scope     int
}

// Holder is where a registered name leads.
type Holder struct {
	RegionID  string
	ObjectID  string
	ScriptID  string
	OwnerOnly bool
}

type Store interface {
	// Visit records that a person arrived in a region.
	Visit(ctx context.Context, userID, regionID string) error
	// Confirmed is whether an object a region says belongs to ownerID can be
	// taken to: the owner has been in that region, or owns it, or the object
	// holds a name registered where one of those was so.
	Confirmed(ctx context.Context, regionID, ownerID, objectID string) (bool, error)
	// Register places a name in a region. When that takes a grid name from
	// another region, that region's id is returned with it.
	Register(ctx context.Context, regionID string, name Name) (Outcome, string, error)
	// Release removes a name if that script in that region holds it.
	Release(ctx context.Context, regionID string, name Name) (bool, error)
	// Find is who holds a grid name.
	Find(ctx context.Context, ownerID, name string) (Holder, error)
	// FindNearby is who holds a nearby name in any of the given regions, in
	// an order that does not change while they do not.
	FindNearby(ctx context.Context, ownerID, name string, regionIDs []string) ([]Holder, error)
	// Move places every name the given objects hold in one region in another.
	// A nearby name its owner already has there stays with its holder.
	Move(ctx context.Context, fromRegionID, toRegionID string, objectIDs []string) error
	// Sync makes the names in a region the ones it lists, and returns the
	// positions in that list of names the region does not have.
	Sync(ctx context.Context, regionID string, names []Name) ([]int, error)
}

type PostgresStore struct{ db *sql.DB }

func NewPostgresStore(db *sql.DB) *PostgresStore { return &PostgresStore{db: db} }

type querier interface {
	QueryRowContext(context.Context, string, ...any) *sql.Row
}

func (s *PostgresStore) Visit(ctx context.Context, userID, regionID string) error {
	if _, err := s.db.ExecContext(ctx, `INSERT INTO region_visits (user_id, region_id)
		VALUES ($1, $2) ON CONFLICT DO NOTHING`, userID, regionID); err != nil {
		return fmt.Errorf("record region visit: %w", err)
	}
	return nil
}

func ownsRegion(ctx context.Context, db querier, regionID, ownerID string) (owns bool, err error) {
	err = db.QueryRowContext(ctx, `SELECT EXISTS (SELECT 1 FROM provisioned_regions
		WHERE id = $1 AND owner_user_id = $2)`, regionID, ownerID).Scan(&owns)
	return owns, err
}

func visited(ctx context.Context, db querier, regionID, ownerID string) (been bool, err error) {
	err = db.QueryRowContext(ctx, `SELECT EXISTS (SELECT 1 FROM region_visits
		WHERE region_id = $1 AND user_id = $2)`, regionID, ownerID).Scan(&been)
	return been, err
}

func holdsConfirmedName(ctx context.Context, db querier, regionID, ownerID, objectID string) (holds bool, err error) {
	err = db.QueryRowContext(ctx, `SELECT EXISTS (SELECT 1 FROM object_names
		WHERE region_id = $1 AND owner_id = $2 AND object_id = $3 AND confirmed)`,
		regionID, ownerID, objectID).Scan(&holds)
	return holds, err
}

func (s *PostgresStore) Confirmed(ctx context.Context, regionID, ownerID, objectID string) (bool, error) {
	for _, check := range []func() (bool, error){
		func() (bool, error) { return visited(ctx, s.db, regionID, ownerID) },
		func() (bool, error) { return ownsRegion(ctx, s.db, regionID, ownerID) },
		func() (bool, error) { return holdsConfirmedName(ctx, s.db, regionID, ownerID, objectID) },
	} {
		if yes, err := check(); err != nil {
			return false, fmt.Errorf("confirm object owner: %w", err)
		} else if yes {
			return true, nil
		}
	}
	return false, nil
}

func (s *PostgresStore) Register(ctx context.Context, regionID string, name Name) (Outcome, string, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return 0, "", fmt.Errorf("begin name registration: %w", err)
	}
	defer tx.Rollback()
	outcome, lost, err := register(ctx, tx, regionID, name)
	if err != nil {
		return 0, "", fmt.Errorf("register object name: %w", err)
	}
	if err := tx.Commit(); err != nil {
		return 0, "", fmt.Errorf("commit name registration: %w", err)
	}
	return outcome, lost, nil
}

func register(ctx context.Context, tx *sql.Tx, regionID string, name Name) (Outcome, string, error) {
	// One registration at a time for each owner, so neither the limit nor
	// who holds the name can change between looking and writing.
	if _, err := tx.ExecContext(ctx, "SELECT pg_advisory_xact_lock(hashtext('object_names' || $1))",
		name.OwnerID); err != nil {
		return 0, "", err
	}
	var known bool
	if err := tx.QueryRowContext(ctx, "SELECT EXISTS (SELECT 1 FROM users WHERE id = $1)",
		name.OwnerID).Scan(&known); err != nil {
		return 0, "", err
	}
	if !known {
		return UnknownOwner, "", nil
	}
	owns, err := ownsRegion(ctx, tx, regionID, name.OwnerID)
	if err != nil {
		return 0, "", err
	}
	been, err := visited(ctx, tx, regionID, name.OwnerID)
	if err != nil {
		return 0, "", err
	}
	// What the name itself is recorded as. An object confirmed only by a
	// name it brought with it does not pass that on to others, or a region
	// it once passed through could go on registering confirmed names.
	confirmed := owns || been

	var heldIn, heldBy string
	var heldConfirmed bool
	err = tx.QueryRowContext(ctx, `SELECT region_id, object_id, confirmed FROM object_names
		WHERE owner_id = $1 AND name = $2 AND scope = $3 AND (scope = 0 OR region_id = $4) FOR UPDATE`,
		name.OwnerID, name.Name, name.Scope, regionID).
		Scan(&heldIn, &heldBy, &heldConfirmed)
	held := err == nil
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return 0, "", err
	}
	lost := ""
	switch {
	case held && heldIn == regionID:
		confirmed = confirmed || (heldConfirmed && heldBy == name.ObjectID)
	case held:
		free := owns
		if !free && !heldConfirmed {
			if free = confirmed; !free {
				if free, err = holdsConfirmedName(ctx, tx, regionID, name.OwnerID, name.ObjectID); err != nil {
					return 0, "", err
				}
			}
		}
		if !free {
			if err := tx.QueryRowContext(ctx, `SELECT NOT EXISTS (
				SELECT 1 FROM provisioned_regions p JOIN regions r ON r.id = p.id
				WHERE p.id = $1 AND r.lease_expires_at > now() - $2 * interval '1 second')`,
				heldIn, int64(abandoned/time.Second)).Scan(&free); err != nil {
				return 0, "", err
			}
		}
		if !free {
			return InUse, "", nil
		}
		lost = heldIn
	default:
		// Counted apart, so that a region the owner has never seen cannot
		// use up the names they can register for themselves.
		var count int
		if err := tx.QueryRowContext(ctx, `SELECT count(*) FROM object_names
			WHERE owner_id = $1 AND confirmed = $2`, name.OwnerID, confirmed).Scan(&count); err != nil {
			return 0, "", err
		}
		if count >= NameLimit {
			return LimitReached, "", nil
		}
	}
	if _, err := tx.ExecContext(ctx, `DELETE FROM object_names WHERE owner_id = $1 AND name = $2
		AND scope = $3 AND (scope = 0 OR region_id = $4)`,
		name.OwnerID, name.Name, name.Scope, regionID); err != nil {
		return 0, "", err
	}
	_, err = tx.ExecContext(ctx, `INSERT INTO object_names
		(owner_id, name, scope, region_id, object_id, script_id, owner_only, confirmed)
		VALUES ($1, $2, $3, $4, $5, $6, $7, $8)`,
		name.OwnerID, name.Name, name.Scope, regionID, name.ObjectID, name.ScriptID, name.OwnerOnly, confirmed)
	return Registered, lost, err
}

func (s *PostgresStore) Release(ctx context.Context, regionID string, name Name) (bool, error) {
	result, err := s.db.ExecContext(ctx, `DELETE FROM object_names WHERE region_id = $1
		AND owner_id = $2 AND name = $3 AND object_id = $4 AND script_id = $5 AND scope = $6`,
		regionID, name.OwnerID, name.Name, name.ObjectID, name.ScriptID, name.Scope)
	if err != nil {
		return false, fmt.Errorf("release object name: %w", err)
	}
	removed, err := result.RowsAffected()
	if err != nil {
		return false, fmt.Errorf("count released object names: %w", err)
	}
	return removed != 0, nil
}

func (s *PostgresStore) Find(ctx context.Context, ownerID, name string) (Holder, error) {
	var holder Holder
	err := s.db.QueryRowContext(ctx, `SELECT region_id, object_id, script_id, owner_only FROM object_names
		WHERE owner_id = $1 AND name = $2 AND scope = 0`, ownerID, name).
		Scan(&holder.RegionID, &holder.ObjectID, &holder.ScriptID, &holder.OwnerOnly)
	if errors.Is(err, sql.ErrNoRows) {
		return Holder{}, ErrNotFound
	}
	if err != nil {
		return Holder{}, fmt.Errorf("find object name: %w", err)
	}
	return holder, nil
}

func (s *PostgresStore) FindNearby(ctx context.Context, ownerID, name string, regionIDs []string) ([]Holder, error) {
	rows, err := s.db.QueryContext(ctx, `SELECT region_id, object_id, script_id, owner_only FROM object_names
		WHERE owner_id = $1 AND name = $2 AND scope = 1 AND region_id = ANY($3::uuid[])
		ORDER BY region_id`, ownerID, name, regionIDs)
	if err != nil {
		return nil, fmt.Errorf("find nearby object names: %w", err)
	}
	defer rows.Close()
	var holders []Holder
	for rows.Next() {
		var holder Holder
		if err := rows.Scan(&holder.RegionID, &holder.ObjectID, &holder.ScriptID, &holder.OwnerOnly); err != nil {
			return nil, fmt.Errorf("read nearby object name: %w", err)
		}
		holders = append(holders, holder)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("read nearby object names: %w", err)
	}
	return holders, nil
}

func (s *PostgresStore) Move(ctx context.Context, fromRegionID, toRegionID string, objectIDs []string) error {
	if fromRegionID == toRegionID {
		return nil
	}
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return fmt.Errorf("begin name move: %w", err)
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx, `DELETE FROM object_names gone USING object_names there
		WHERE gone.region_id = $1 AND gone.object_id = ANY($3::uuid[]) AND gone.scope = 1
		AND there.region_id = $2 AND there.scope = 1
		AND there.owner_id = gone.owner_id AND there.name = gone.name`,
		fromRegionID, toRegionID, objectIDs); err != nil {
		return fmt.Errorf("leave nearby names with their holders: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `UPDATE object_names SET region_id = $2, placed_at = now()
		WHERE region_id = $1 AND object_id = ANY($3::uuid[])`, fromRegionID, toRegionID, objectIDs); err != nil {
		return fmt.Errorf("move object names: %w", err)
	}
	if err := tx.Commit(); err != nil {
		return fmt.Errorf("commit name move: %w", err)
	}
	return nil
}

func (s *PostgresStore) Sync(ctx context.Context, regionID string, names []Name) ([]int, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return nil, fmt.Errorf("begin name sync: %w", err)
	}
	defer tx.Rollback()
	owners := make([]string, len(names))
	texts := make([]string, len(names))
	scopes := make([]int32, len(names))
	lost := make([]int, 0)
	for index, name := range names {
		owners[index], texts[index], scopes[index] = name.OwnerID, name.Name, int32(name.Scope)
		result, err := tx.ExecContext(ctx, `UPDATE object_names
			SET object_id = $4, script_id = $5, owner_only = $6
			WHERE region_id = $1 AND owner_id = $2 AND name = $3 AND scope = $7`,
			regionID, name.OwnerID, name.Name, name.ObjectID, name.ScriptID, name.OwnerOnly, name.Scope)
		if err != nil {
			return nil, fmt.Errorf("sync object name: %w", err)
		}
		if found, err := result.RowsAffected(); err != nil {
			return nil, fmt.Errorf("count synced object names: %w", err)
		} else if found == 0 {
			lost = append(lost, index)
		}
	}
	if _, err := tx.ExecContext(ctx, `DELETE FROM object_names WHERE region_id = $1
		AND placed_at < now() - $2 * interval '1 second'
		AND (owner_id, name, scope) NOT IN (SELECT * FROM unnest($3::uuid[], $4::text[], $5::int[]))`,
		regionID, int64(settled/time.Second), owners, texts, scopes); err != nil {
		return nil, fmt.Errorf("remove names a region no longer holds: %w", err)
	}
	if err := tx.Commit(); err != nil {
		return nil, fmt.Errorf("commit name sync: %w", err)
	}
	return lost, nil
}
