package messages

import (
	"context"
	"database/sql"
	"fmt"
	"os"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/identity"
	_ "github.com/jackc/pgx/v5/stdlib"
)

// What waits for one person is the first hundred and the last hundred; the
// middle goes, and what has been delivered or waits for someone else stays.
func TestPostgresKeepsTheOldestAndNewestWaiting(t *testing.T) {
	databaseURL := os.Getenv("HOMEWORLDZ_TEST_DATABASE_URL")
	if databaseURL == "" {
		t.Skip("HOMEWORLDZ_TEST_DATABASE_URL is not configured")
	}
	db, err := sql.Open("pgx", databaseURL)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = db.Close() })
	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	defer cancel()
	nonce := time.Now().UnixNano()
	users := make([]string, 0, 2)
	for _, name := range []string{"messages.a", "messages.b"} {
		user, err := identity.NewPostgresStore(db).CreateUser(ctx, fmt.Sprintf("%s.%d", name, nonce), "integration-password")
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { _, _ = db.Exec("DELETE FROM users WHERE id = $1", user.ID) })
		users = append(users, user.ID)
	}
	// Runs before the users go, which the messages refer to.
	t.Cleanup(func() {
		_, _ = db.Exec("DELETE FROM instant_messages WHERE from_user_id = $1 OR from_user_id = $2", users[0], users[1])
	})
	store := NewPostgresStore(db)
	delivered, err := store.Create(ctx, users[0], users[1], "delivered")
	if err != nil {
		t.Fatal(err)
	}
	if err := store.MarkDelivered(ctx, []string{delivered.ID}); err != nil {
		t.Fatal(err)
	}
	if _, err := store.Create(ctx, users[1], users[0], "other way"); err != nil {
		t.Fatal(err)
	}
	const sent = KeepOldest + KeepNewest + 25
	for index := 0; index < sent; index++ {
		if _, err := store.Create(ctx, users[0], users[1], fmt.Sprintf("%d", index)); err != nil {
			t.Fatal(err)
		}
	}
	waiting, err := store.Undelivered(ctx, users[1], sent)
	if err != nil {
		t.Fatal(err)
	}
	if len(waiting) != KeepOldest+KeepNewest {
		t.Fatalf("%d wait, want %d", len(waiting), KeepOldest+KeepNewest)
	}
	for index, message := range waiting {
		want := index
		if index >= KeepOldest {
			want = index + 25
		}
		if message.Message != fmt.Sprintf("%d", want) {
			t.Fatalf("message %d is %q, want %d", index, message.Message, want)
		}
	}
	var kept int
	if err := db.QueryRowContext(ctx, `SELECT count(*) FROM instant_messages
		WHERE id = $1 OR (to_user_id = $2 AND delivered_at IS NULL)`, delivered.ID, users[0]).Scan(&kept); err != nil {
		t.Fatal(err)
	}
	if kept != 2 {
		t.Fatalf("%d of the two unrelated messages remain", kept)
	}
}
