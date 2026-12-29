package objectnames

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"os"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/identifier"
	"github.com/homeworldz/server/grid/internal/identity"
	"github.com/homeworldz/server/grid/internal/provisioning"
	_ "github.com/jackc/pgx/v5/stdlib"
)

type fixture struct {
	t     *testing.T
	ctx   context.Context
	db    *sql.DB
	store *PostgresStore
}

func newFixture(t *testing.T) *fixture {
	databaseURL := os.Getenv("HOMEWORLDZ_TEST_DATABASE_URL")
	if databaseURL == "" {
		t.Skip("HOMEWORLDZ_TEST_DATABASE_URL is not configured")
	}
	db, err := sql.Open("pgx", databaseURL)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = db.Close() })
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	t.Cleanup(cancel)
	return &fixture{t, ctx, db, NewPostgresStore(db)}
}

func (f *fixture) must(err error) {
	f.t.Helper()
	if err != nil {
		f.t.Fatal(err)
	}
}

func (f *fixture) id() string {
	f.t.Helper()
	id, err := identifier.NewUUID()
	f.must(err)
	return id
}

func (f *fixture) user() string {
	f.t.Helper()
	user, err := identity.NewPostgresStore(f.db).CreateUser(f.ctx,
		fmt.Sprintf("names.%d", time.Now().UnixNano()), "integration-password")
	f.must(err)
	f.t.Cleanup(func() {
		_, _ = f.db.Exec("DELETE FROM object_names WHERE owner_id = $1", user.ID)
		_, _ = f.db.Exec("DELETE FROM region_visits WHERE user_id = $1", user.ID)
		_, _ = f.db.Exec("DELETE FROM users WHERE id = $1", user.ID)
	})
	return user.ID
}

var nextGridX = int(time.Now().UnixNano()%1000000) * 1000

// A region that is online, and whose it is.
func (f *fixture) region(owner string) string {
	f.t.Helper()
	id := f.id()
	nextGridX += 10
	_, err := f.db.ExecContext(f.ctx, `INSERT INTO provisioned_regions
		(id, name, owner_user_id, grid_x, grid_y, access_key_hash)
		VALUES ($1, $2, NULLIF($3, '')::uuid, $4, 7, sha256('key'))`, id, "names "+id, owner, nextGridX)
	f.must(err)
	_, err = f.db.ExecContext(f.ctx, `INSERT INTO regions
		(id, name, grid_x, grid_y, public_endpoint, lease_expires_at)
		VALUES ($1, $2, $3, 7, 'http://region.invalid', now() + interval '1 minute')`, id, "names "+id, nextGridX)
	f.must(err)
	f.t.Cleanup(func() {
		_, _ = f.db.Exec("DELETE FROM object_names WHERE region_id = $1", id)
		_, _ = f.db.Exec("DELETE FROM regions WHERE id = $1", id)
		_, _ = f.db.Exec("DELETE FROM provisioned_regions WHERE id = $1", id)
	})
	return id
}

func (f *fixture) register(region string, name Name, want Outcome, wantLost string) {
	f.t.Helper()
	outcome, lost, err := f.store.Register(f.ctx, region, name)
	f.must(err)
	if outcome != want || lost != wantLost {
		f.t.Fatalf("register = %v, lost %q; want %v, lost %q", outcome, lost, want, wantLost)
	}
}

func (f *fixture) confirmed(region, owner, object string, want bool) {
	f.t.Helper()
	got, err := f.store.Confirmed(f.ctx, region, owner, object)
	f.must(err)
	if got != want {
		f.t.Fatalf("confirmed = %v, want %v", got, want)
	}
}

func (f *fixture) holder(owner, name, wantRegion string) {
	f.t.Helper()
	holder, err := f.store.Find(f.ctx, owner, name)
	if wantRegion == "" {
		if !errors.Is(err, ErrNotFound) {
			f.t.Fatalf("find = %+v, %v; want nobody", holder, err)
		}
		return
	}
	f.must(err)
	if holder.RegionID != wantRegion {
		f.t.Fatalf("held in %s, want %s", holder.RegionID, wantRegion)
	}
}

// An owner is confirmed only where the owner has been, or in a region that is
// theirs, or for an object that brought a confirmed name.
func TestPostgresOwnerIsConfirmedOnlyWhereKnown(t *testing.T) {
	f := newFixture(t)
	owner, landlord := f.user(), f.user()
	home, away, own := f.region(landlord), f.region(landlord), f.region(owner)
	train, other := f.id(), f.id()
	f.confirmed(home, owner, train, false)
	f.confirmed(own, owner, train, true)
	f.must(f.store.Visit(f.ctx, owner, home))
	f.must(f.store.Visit(f.ctx, owner, home))
	f.confirmed(home, owner, train, true)
	f.confirmed(away, owner, train, false)

	// It carries that to where its owner has never been, and no other object
	// there gains by it.
	f.register(home, Name{owner, "Train", train, f.id(), false, ScopeGrid}, Registered, "")
	f.must(f.store.Move(f.ctx, home, away, []string{train}))
	f.holder(owner, "Train", away)
	f.confirmed(away, owner, train, true)
	f.confirmed(away, owner, other, false)
	// Nor does a name it registers there vouch for anything.
	f.register(away, Name{owner, "Second", train, f.id(), false, ScopeGrid}, Registered, "")
	_, err := f.store.Release(f.ctx, away, Name{OwnerID: owner, Name: "Train", ObjectID: train, ScriptID: f.id()})
	f.must(err)
	f.holder(owner, "Train", away) // another script's to release
	_, err = f.db.ExecContext(f.ctx, "DELETE FROM object_names WHERE owner_id = $1 AND name = 'Train'", owner)
	f.must(err)
	f.confirmed(away, owner, train, false)

	// Under a new owner the region must be visited again.
	f.register(home, Name{owner, "Shop", other, f.id(), false, ScopeGrid}, Registered, "")
	regions := provisioning.NewPostgresStore(f.db)
	_, err = regions.Update(f.ctx, home, provisioning.Update{OwnerUserID: &owner})
	f.must(err)
	_, err = regions.Update(f.ctx, home, provisioning.Update{OwnerUserID: &landlord})
	f.must(err)
	f.confirmed(home, owner, other, false)
	f.holder(owner, "Shop", home)
	f.must(regions.Delete(f.ctx, home))
	f.holder(owner, "Shop", "")
}

// A name in use in one region is not another region's to take.
func TestPostgresNameInUseElsewhereStays(t *testing.T) {
	f := newFixture(t)
	owner, landlord := f.user(), f.user()
	first, second, own := f.region(landlord), f.region(landlord), f.region(owner)
	name := func(object string) Name { return Name{owner, "Door", object, f.id(), false, ScopeGrid} }
	f.register(first, Name{f.id(), "Door", f.id(), f.id(), false, ScopeGrid}, UnknownOwner, "")

	// Neither confirmed: whoever has it keeps it.
	f.register(first, name(f.id()), Registered, "")
	f.register(second, name(f.id()), InUse, "")
	f.holder(owner, "Door", first)
	// In one region the latest has it.
	latest := name(f.id())
	f.register(first, latest, Registered, "")
	// A confirmed owner takes it from one that is not.
	f.must(f.store.Visit(f.ctx, owner, second))
	f.register(second, name(f.id()), Registered, first)
	f.register(first, latest, InUse, "")
	// The owner's own region takes it from any.
	f.register(own, name(f.id()), Registered, second)
	f.register(second, name(f.id()), InUse, "")
	// One long offline keeps nothing.
	_, err := f.db.ExecContext(f.ctx, "UPDATE regions SET lease_expires_at = now() - interval '23 hours' WHERE id = $1", own)
	f.must(err)
	f.register(second, name(f.id()), InUse, "")
	_, err = f.db.ExecContext(f.ctx, "UPDATE regions SET lease_expires_at = now() - interval '25 hours' WHERE id = $1", own)
	f.must(err)
	f.register(second, name(f.id()), Registered, own)

	// A region moves, releases and describes only what is in it.
	mine := name(f.id())
	f.register(second, mine, Registered, "")
	f.must(f.store.Move(f.ctx, first, first, []string{mine.ObjectID}))
	f.holder(owner, "Door", second)
	released, err := f.store.Release(f.ctx, first, mine)
	f.must(err)
	if released {
		t.Fatal("a region released a name held in another")
	}
	lost, err := f.store.Sync(f.ctx, first, []Name{mine})
	f.must(err)
	if len(lost) != 1 || lost[0] != 0 {
		t.Fatalf("lost = %v, want the name held elsewhere", lost)
	}
	f.holder(owner, "Door", second)
	released, err = f.store.Release(f.ctx, second, mine)
	f.must(err)
	if !released {
		t.Fatal("the holder could not release its name")
	}
	f.holder(owner, "Door", "")
}

func TestPostgresNameLimitAndSync(t *testing.T) {
	f := newFixture(t)
	owner, landlord := f.user(), f.user()
	stranger, own := f.region(landlord), f.region(owner)
	object, script := f.id(), f.id()
	// A region the owner has never seen uses up only its own allowance.
	_, err := f.db.ExecContext(f.ctx, `INSERT INTO object_names
		(owner_id, name, scope, region_id, object_id, script_id, owner_only, confirmed)
		SELECT $1, 'n' || n, 0, $2, $3, $4, false, false FROM generate_series(1, $5) n`,
		owner, stranger, object, script, NameLimit)
	f.must(err)
	f.register(stranger, Name{owner, "more", object, script, false, ScopeGrid}, LimitReached, "")
	f.register(stranger, Name{owner, "n1", object, script, true, ScopeGrid}, Registered, "")
	f.register(own, Name{owner, "more", object, script, false, ScopeGrid}, Registered, "")

	// What a region lists is brought up to date; what it does not is gone,
	// unless it has only just come.
	moved := f.id()
	lost, err := f.store.Sync(f.ctx, own, []Name{{owner, "more", moved, script, true, ScopeGrid}})
	f.must(err)
	holder, err := f.store.Find(f.ctx, owner, "more")
	f.must(err)
	if len(lost) != 0 || holder.ObjectID != moved || !holder.OwnerOnly {
		t.Fatalf("after sync: lost %v, holder %+v", lost, holder)
	}
	_, err = f.store.Sync(f.ctx, own, nil)
	f.must(err)
	f.holder(owner, "more", own)
	_, err = f.db.ExecContext(f.ctx, "UPDATE object_names SET placed_at = now() - interval '61 seconds' WHERE owner_id = $1", owner)
	f.must(err)
	_, err = f.store.Sync(f.ctx, own, nil)
	f.must(err)
	f.holder(owner, "more", "")
	f.holder(owner, "n1", stranger)
}

// A nearby name is held once in each region, and is found only in the regions
// asked about.
func TestPostgresNearbyNames(t *testing.T) {
	f := newFixture(t)
	owner, landlord := f.user(), f.user()
	first, second, third := f.region(landlord), f.region(landlord), f.region(landlord)
	nearby := func(want ...string) {
		t.Helper()
		holders, err := f.store.FindNearby(f.ctx, owner, "Mile", []string{first, second})
		f.must(err)
		got := map[string]bool{}
		for _, holder := range holders {
			got[holder.ObjectID] = true
		}
		if len(holders) != len(want) {
			t.Fatalf("holders = %+v, want %v", holders, want)
		}
		for _, object := range want {
			if !got[object] {
				t.Fatalf("holders = %+v, want %v", holders, want)
			}
		}
	}
	name := func(object string, scope int) Name { return Name{owner, "Mile", object, f.id(), false, scope} }
	a, b, c, everywhere := f.id(), f.id(), f.id(), f.id()
	f.register(first, name(a, ScopeNearby), Registered, "")
	f.register(second, name(b, ScopeNearby), Registered, "")
	f.register(third, name(c, ScopeNearby), Registered, "")
	f.register(third, name(everywhere, ScopeGrid), Registered, "")
	nearby(a, b)
	f.holder(owner, "Mile", third)
	// The latest in a region has it there, and nowhere else.
	a = f.id()
	f.register(first, name(a, ScopeNearby), Registered, "")
	nearby(a, b)

	// Moving to where there is one, it is left with the one there; the grid
	// name beside it goes along.
	f.must(f.store.Move(f.ctx, third, second, []string{c, everywhere}))
	nearby(a, b)
	f.holder(owner, "Mile", second)
	f.must(f.store.Move(f.ctx, first, third, []string{a}))
	nearby(b)
	f.must(f.store.Move(f.ctx, third, first, []string{a}))
	nearby(a, b)

	// A region's list and its releases tell the scopes apart.
	lost, err := f.store.Sync(f.ctx, first, []Name{name(a, ScopeGrid)})
	f.must(err)
	if len(lost) != 1 {
		t.Fatalf("lost = %v", lost)
	}
	_, err = f.db.ExecContext(f.ctx, "UPDATE object_names SET placed_at = now() - interval '61 seconds' WHERE owner_id = $1", owner)
	f.must(err)
	_, err = f.store.Sync(f.ctx, second, []Name{name(b, ScopeNearby)})
	f.must(err)
	nearby(a, b)
	f.holder(owner, "Mile", "")
}
