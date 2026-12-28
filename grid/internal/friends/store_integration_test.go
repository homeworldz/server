package friends

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"os"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/identity"
	_ "github.com/jackc/pgx/v5/stdlib"
)

func TestPostgresFriendshipLifecycle(t *testing.T) {
	databaseURL := os.Getenv("HOMEWORLDZ_TEST_DATABASE_URL")
	if databaseURL == "" {
		t.Skip("HOMEWORLDZ_TEST_DATABASE_URL is not configured")
	}
	db, err := sql.Open("pgx", databaseURL)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = db.Close() })
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	ids := make([]string, 0, 2)
	for _, name := range []string{"friends.a", "friends.b"} {
		user, err := identity.NewPostgresStore(db).CreateUser(ctx,
			fmt.Sprintf("%s.%d", name, time.Now().UnixNano()), "integration-password")
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() {
			_, _ = db.Exec("DELETE FROM friendships WHERE user_id = $1 OR friend_id = $1", user.ID)
			_, _ = db.Exec("DELETE FROM friendship_offers WHERE from_user_id = $1 OR to_user_id = $1", user.ID)
			_, _ = db.Exec("DELETE FROM users WHERE id = $1", user.ID)
		})
		ids = append(ids, user.ID)
	}
	a, b := ids[0], ids[1]
	store := NewPostgresStore(db)
	must := func(err error) {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
	}
	offers := func(to string, all bool) int {
		t.Helper()
		list, err := store.Offers(ctx, to, all)
		must(err)
		return len(list)
	}

	if err := store.Accept(ctx, b, a); !errors.Is(err, ErrNoOffer) {
		t.Fatalf("accepting without an offer = %v", err)
	}
	must(store.Offer(ctx, a, b, "hi"))
	if offers(b, false) != 1 || offers(a, true) != 0 {
		t.Fatal("the offer is not waiting for its recipient alone")
	}
	must(store.MarkShown(ctx, a, b))
	if offers(b, false) != 0 || offers(b, true) != 1 {
		t.Fatal("a shown offer should wait for an answer without being new")
	}
	must(store.Decline(ctx, b, a))
	if err := store.Decline(ctx, b, a); !errors.Is(err, ErrNoOffer) {
		t.Fatalf("declining twice = %v", err)
	}

	must(store.Offer(ctx, a, b, "hi"))
	must(store.Offer(ctx, b, a, "hi yourself"))
	must(store.Accept(ctx, b, a))
	if offers(a, true) != 0 || offers(b, true) != 0 {
		t.Fatal("an offer outlived its acceptance")
	}
	if err := store.Offer(ctx, a, b, "again"); !errors.Is(err, ErrAlreadyFriends) {
		t.Fatalf("offering to a friend = %v", err)
	}
	for _, step := range []struct{ asked, before, after int }{{2, 1, 3}, {2, 3, 0}} {
		if before, after, err := store.SetRights(ctx, a, b, step.asked); err != nil || before != step.before || after != step.after {
			t.Fatalf("rights %d: %d then %d, %v", step.asked, before, after, err)
		}
	}
	mine, err := store.List(ctx, a)
	must(err)
	theirs, err := store.List(ctx, b)
	must(err)
	if len(mine) != 1 || mine[0] != (Friend{b, 0, 1}) || len(theirs) != 1 || theirs[0] != (Friend{a, 1, 0}) {
		t.Fatalf("lists = %+v and %+v", mine, theirs)
	}
	must(store.Remove(ctx, b, a))
	if mine, err = store.List(ctx, a); err != nil || len(mine) != 0 {
		t.Fatalf("list after removal = %+v, %v", mine, err)
	}
	if _, _, err := store.SetRights(ctx, a, b, 1); !errors.Is(err, ErrNotFriends) {
		t.Fatalf("rights without a friendship = %v", err)
	}
}
