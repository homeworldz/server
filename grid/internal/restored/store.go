package restored

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"net/mail"
	"strings"
)

// Creator is somebody an archive says made things in it.
type Creator struct {
	ID   string `json:"id"`
	Name string `json:"name,omitempty"`
	// Data is OpenSim's "address;name" for a creator of another grid.
	Data string `json:"creatorData,omitempty"`
	// Things is how many prims and items name them.
	Things int `json:"things"`
}

// Resident is somebody who was on a grid that has closed.
type Resident struct{ ID, Name string }

// Outcome is what became of one creator.
type Outcome struct {
	Creator
	Username string
	// Account is true for somebody who has an account of their own here.
	Account bool
	New     bool
	// Held is the name that was claimed and is not shown, and KnownAs says who
	// we know by it.
	Held    string
	KnownAs string
	// Trouble is why a home grid gave no name.
	Trouble string
}

type namer interface {
	Name(ctx context.Context, address, id string) (string, error)
}

// Store keeps the accounts.
type Store struct {
	db    *sql.DB
	grids namer
}

func NewStore(db *sql.DB, grids namer) *Store { return &Store{db: db, grids: grids} }

// How far a name is to be believed, by where it came from.
var trust = map[string]int{"none": 0, "archive": 1, "home-grid": 2, "residents": 3, "operator": 4}

type found struct{ name, source, label, home, trouble string }

// Admit gives every creator an account: their own if they have one here, else
// one that stands for them. All of them are admitted, or none.
//
// from labels those whose grid nothing tells.
func (s *Store) Admit(ctx context.Context, archive, from string, creators []Creator) ([]Outcome, error) {
	if !ValidLabel(from) {
		return nil, fmt.Errorf("%q cannot be a label: up to %d letters and digits", from, maximumLabel)
	}
	// Other grids are asked before the transaction, which should not wait on them.
	facts := make([]found, len(creators))
	unreachable := map[string]string{}
	for index, creator := range creators {
		fact, err := s.look(ctx, creator, from, unreachable)
		if err != nil {
			return nil, err
		}
		facts[index] = fact
	}
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return nil, fmt.Errorf("begin admitting creators: %w", err)
	}
	defer tx.Rollback() //nolint:errcheck // no-op after Commit
	// Names are numbered and compared across the whole table.
	if _, err := tx.ExecContext(ctx, "LOCK TABLE restored_creators IN EXCLUSIVE MODE"); err != nil {
		return nil, fmt.Errorf("lock restored creators: %w", err)
	}
	accounts, err := accountNames(ctx, tx)
	if err != nil {
		return nil, err
	}
	outcomes := make([]Outcome, 0, len(creators))
	for index, creator := range creators {
		outcome, err := admit(ctx, tx, archive, creator, facts[index], accounts)
		if err != nil {
			return nil, fmt.Errorf("creator %s: %w", creator.ID, err)
		}
		outcomes = append(outcomes, outcome)
	}
	if err := tx.Commit(); err != nil {
		return nil, fmt.Errorf("commit restored creators: %w", err)
	}
	return outcomes, nil
}

func (s *Store) look(ctx context.Context, creator Creator, from string, unreachable map[string]string) (found, error) {
	var name, grid string
	err := s.db.QueryRowContext(ctx, "SELECT name, grid FROM former_residents WHERE id = $1", creator.ID).
		Scan(&name, &grid)
	if err == nil {
		return found{name: name, source: "residents", label: grid}, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return found{}, fmt.Errorf("look up resident %s: %w", creator.ID, err)
	}
	home, given := HomeOf(creator.Data)
	fact := found{name: CleanName(given), source: "archive", label: from, home: home}
	if fact.name == "" {
		fact.name = CleanName(creator.Name)
	}
	if fact.name == "" {
		fact.source = "none"
	}
	if home == "" {
		return fact, nil
	}
	fact.label = LabelHypergrid
	var has bool
	if err := s.db.QueryRowContext(ctx, `SELECT EXISTS (SELECT 1 FROM users WHERE id = $1 AND kind <> 'restored')`,
		creator.ID).Scan(&has); err != nil {
		return found{}, fmt.Errorf("look up account %s: %w", creator.ID, err)
	}
	if has {
		return fact, nil
	}
	if trouble, down := unreachable[home]; down {
		fact.trouble = trouble
		return fact, nil
	}
	asked, err := s.grids.Name(ctx, home, creator.ID)
	switch {
	case err == nil:
		fact.name, fact.source = asked, "home-grid"
	case ctx.Err() != nil:
		return found{}, ctx.Err()
	case errors.Is(err, ErrUnknownThere):
		fact.trouble = home + ": " + err.Error()
	default:
		// One failure is enough: an archive may hold hundreds of its users.
		fact.trouble = home + ": " + err.Error()
		unreachable[home] = fact.trouble
	}
	return fact, nil
}

// accountNames is everybody's own account by the key of its name.
func accountNames(ctx context.Context, tx *sql.Tx) (map[string]string, error) {
	rows, err := tx.QueryContext(ctx, "SELECT username FROM users WHERE kind <> 'restored'")
	if err != nil {
		return nil, fmt.Errorf("list account names: %w", err)
	}
	defer rows.Close()
	names := map[string]string{}
	for rows.Next() {
		var name string
		if err := rows.Scan(&name); err != nil {
			return nil, fmt.Errorf("scan account name: %w", err)
		}
		names[NameKey(name)] = name
	}
	return names, rows.Err()
}

func admit(ctx context.Context, tx *sql.Tx, archive string, creator Creator, fact found,
	accounts map[string]string) (Outcome, error) {
	outcome := Outcome{Creator: creator, Trouble: fact.trouble}
	var kind string
	err := tx.QueryRowContext(ctx, "SELECT username, kind FROM users WHERE id = $1", creator.ID).
		Scan(&outcome.Username, &kind)
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return outcome, fmt.Errorf("find account: %w", err)
	}
	outcome.New = err != nil
	if !outcome.New && kind != "restored" {
		outcome.Account = true
		return outcome, nil
	}

	key := NameKey(fact.name)
	// A name from the residents' list is theirs whoever else has it.
	if fact.source == "archive" || fact.source == "home-grid" {
		outcome.KnownAs, err = knownAs(ctx, tx, creator.ID, key, accounts)
		if err != nil {
			return outcome, err
		}
	}
	held := outcome.KnownAs != ""
	if !outcome.New {
		var source, label string
		var before sql.NullString
		var wasHeld bool
		if err := tx.QueryRowContext(ctx, `
			SELECT name_source, label, claimed_name, held FROM restored_creators WHERE user_id = $1`,
			creator.ID).Scan(&source, &label, &before, &wasHeld); err != nil {
			return outcome, fmt.Errorf("find what is known: %w", err)
		}
		better := trust[fact.source] > trust[source]
		relabelled := fact.source == source && label == LabelRestored && fact.label != label
		if !better && !relabelled {
			if wasHeld {
				outcome.Held = before.String
			} else {
				outcome.KnownAs = ""
			}
			return outcome, nil
		}
		if !better {
			// The name stands as it was; only where it is from is news.
			fact.name, held = before.String, wasHeld
			key = NameKey(fact.name)
		} else if held && !wasHeld && source != "none" {
			// Never take away a name that is shown for one that cannot be.
			outcome.Held = fact.name
			return outcome, nil
		}
	}
	shown := fact.name
	if held {
		outcome.Held, shown = fact.name, ""
	} else {
		outcome.KnownAs = ""
	}
	outcome.Username, err = freeName(ctx, tx, creator.ID, shown, fact.label)
	if err != nil {
		return outcome, err
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO users (id, username, kind) VALUES ($1, $2, 'restored')
		ON CONFLICT (id) DO UPDATE SET username = EXCLUDED.username`,
		creator.ID, outcome.Username); err != nil {
		return outcome, fmt.Errorf("write account: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		INSERT INTO restored_creators
			(user_id, claimed_name, name_key, home_grid, label, name_source, held, first_archive)
		VALUES ($1, NULLIF($2, ''), NULLIF($3, ''), NULLIF($4, ''), $5, $6, $7, $8)
		ON CONFLICT (user_id) DO UPDATE SET claimed_name = EXCLUDED.claimed_name,
			name_key = EXCLUDED.name_key, label = EXCLUDED.label, name_source = EXCLUDED.name_source,
			home_grid = COALESCE(EXCLUDED.home_grid, restored_creators.home_grid), held = EXCLUDED.held`,
		creator.ID, fact.name, key, fact.home, fact.label, fact.source, held, archive); err != nil {
		return outcome, fmt.Errorf("write what is known: %w", err)
	}
	return outcome, nil
}

// knownAs says who we know by a name under another id, or nothing.
func knownAs(ctx context.Context, tx *sql.Tx, id, key string, accounts map[string]string) (string, error) {
	if name, known := accounts[key]; known {
		return "the account " + name, nil
	}
	var name, grid string
	err := tx.QueryRowContext(ctx, `
		SELECT name, grid FROM former_residents WHERE name_key = $1 AND id <> $2 LIMIT 1`, key, id).
		Scan(&name, &grid)
	if err == nil {
		return name + " of " + grid, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return "", fmt.Errorf("compare with residents: %w", err)
	}
	err = tx.QueryRowContext(ctx, `
		SELECT users.username FROM restored_creators JOIN users ON users.id = user_id
		WHERE name_key = $1 AND user_id <> $2 AND NOT held LIMIT 1`, key, id).Scan(&name)
	if errors.Is(err, sql.ErrNoRows) {
		return "", nil
	}
	if err != nil {
		return "", fmt.Errorf("compare with restored creators: %w", err)
	}
	return Shown(name), nil
}

// Shown is a username as a viewer shows it.
func Shown(username string) string { return strings.Replace(username, ".", " ", 1) }

// freeName is an account name nobody else has.
func freeName(ctx context.Context, tx *sql.Tx, id, name, label string) (string, error) {
	if name == "" {
		var next int
		if err := tx.QueryRowContext(ctx, `
			SELECT COALESCE(max(substring(username FROM '^User([0-9]{5,9})\.Unknown ')::int), 0) + 1
			FROM users WHERE kind = 'restored'`).Scan(&next); err != nil {
			return "", fmt.Errorf("number an unknown creator: %w", err)
		}
		return username(fmt.Sprintf("User%05d Unknown", next), label), nil
	}
	for number := 1; ; number++ {
		candidate := username(name, label)
		if number > 1 {
			first, last, found := strings.Cut(name, " ")
			if !found {
				last = "Resident"
			}
			candidate = username(fmt.Sprintf("%s %s %d", first, last, number), label)
		}
		var taken bool
		if err := tx.QueryRowContext(ctx, `
			SELECT EXISTS (SELECT 1 FROM users WHERE username = $1 AND id <> $2)`, candidate, id).
			Scan(&taken); err != nil {
			return "", fmt.Errorf("look for a free name: %w", err)
		}
		if !taken {
			return candidate, nil
		}
	}
}

// Approve shows a name that was held back, or, given one, sets the name.
func (s *Store) Approve(ctx context.Context, id, name string) (string, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return "", fmt.Errorf("begin approving: %w", err)
	}
	defer tx.Rollback() //nolint:errcheck // no-op after Commit
	var claimed sql.NullString
	var label string
	err = tx.QueryRowContext(ctx, `
		SELECT claimed_name, label FROM restored_creators WHERE user_id = $1 FOR UPDATE`, id).
		Scan(&claimed, &label)
	if errors.Is(err, sql.ErrNoRows) {
		return "", fmt.Errorf("%s is not a restored creator", id)
	}
	if err != nil {
		return "", fmt.Errorf("find restored creator: %w", err)
	}
	if name == "" {
		name = claimed.String
	}
	if name = CleanName(name); name == "" {
		return "", errors.New("no name was ever claimed for them; give one")
	}
	account, err := freeName(ctx, tx, id, name, label)
	if err != nil {
		return "", err
	}
	if _, err := tx.ExecContext(ctx, "UPDATE users SET username = $2 WHERE id = $1", id, account); err != nil {
		return "", fmt.Errorf("rename: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `UPDATE restored_creators
		SET claimed_name = $2, name_key = $3, name_source = 'operator', held = false WHERE user_id = $1`,
		id, name, NameKey(name)); err != nil {
		return "", fmt.Errorf("record the approval: %w", err)
	}
	if err := tx.Commit(); err != nil {
		return "", fmt.Errorf("commit approval: %w", err)
	}
	return account, nil
}

// LoadResidents records the people of a closed grid, replacing what was known
// of the same ids. It returns how many there were.
func (s *Store) LoadResidents(ctx context.Context, grid string, residents []Resident) (int, error) {
	if !ValidLabel(grid) {
		return 0, fmt.Errorf("%q cannot be a label: up to %d letters and digits", grid, maximumLabel)
	}
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return 0, fmt.Errorf("begin loading residents: %w", err)
	}
	defer tx.Rollback() //nolint:errcheck // no-op after Commit
	for _, resident := range residents {
		name := CleanName(resident.Name)
		if name == "" {
			return 0, fmt.Errorf("%s has no usable name", resident.ID)
		}
		if _, err := tx.ExecContext(ctx, `
			INSERT INTO former_residents (id, name, name_key, grid) VALUES ($1, $2, $3, $4)
			ON CONFLICT (id) DO UPDATE SET name = EXCLUDED.name, name_key = EXCLUDED.name_key,
				grid = EXCLUDED.grid`, resident.ID, name, NameKey(name), grid); err != nil {
			return 0, fmt.Errorf("record resident %s: %w", resident.ID, err)
		}
	}
	if err := tx.Commit(); err != nil {
		return 0, fmt.Errorf("commit residents: %w", err)
	}
	return len(residents), nil
}

// LoadEmails records the address a closed grid had for each of its residents,
// given in the place of a name. It returns how many were kept: one for nobody
// known, or that is not an address, is passed over.
func (s *Store) LoadEmails(ctx context.Context, addresses []Resident) (int, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return 0, fmt.Errorf("begin loading addresses: %w", err)
	}
	defer tx.Rollback() //nolint:errcheck // no-op after Commit
	kept := 0
	for _, entry := range addresses {
		parsed, err := mail.ParseAddress(entry.Name)
		if err != nil || parsed.Address != entry.Name || len(entry.Name) > 254 {
			continue
		}
		result, err := tx.ExecContext(ctx, `
			INSERT INTO former_resident_emails (resident_id, email)
			SELECT id, $2 FROM former_residents WHERE id = $1
			ON CONFLICT (resident_id) DO UPDATE SET email = EXCLUDED.email`, entry.ID, entry.Name)
		if err != nil {
			return 0, fmt.Errorf("record the address of %s: %w", entry.ID, err)
		}
		if count, err := result.RowsAffected(); err == nil {
			kept += int(count)
		}
	}
	if err := tx.Commit(); err != nil {
		return 0, fmt.Errorf("commit addresses: %w", err)
	}
	return kept, nil
}
