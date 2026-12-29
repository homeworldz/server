package webaccount

import (
	"context"
	"database/sql"
	"errors"
	"fmt"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/identifier"
	"github.com/homeworldz/server/grid/internal/restored"
	_ "github.com/jackc/pgx/v5/stdlib"
)

// Somebody registering under a former resident's name gets nowhere without the
// code sent to that resident, and the resident gets the id they had.
func TestRegistrationUnderAFormerResidentsName(t *testing.T) {
	databaseURL := os.Getenv("HOMEWORLDZ_TEST_DATABASE_URL")
	if databaseURL == "" {
		t.Skip("HOMEWORLDZ_TEST_DATABASE_URL is not configured")
	}
	db, err := sql.Open("pgx", databaseURL)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = db.Close() })
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	must := func(err error) {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
	}
	store := NewPostgresStore(db)
	creators := restored.NewStore(db, nil)
	unique := strings.Map(func(r rune) rune { return 'a' + (r - '0') }, fmt.Sprint(time.Now().UnixNano()))
	unique = unique[len(unique)-14:]
	resident := func(first, email string) string {
		t.Helper()
		id, err := identifier.NewUUID()
		must(err)
		t.Cleanup(func() {
			_, _ = db.Exec("DELETE FROM users WHERE id = $1", id)
			_, _ = db.Exec("DELETE FROM former_residents WHERE id = $1", id)
		})
		_, err = creators.LoadResidents(ctx, "InWorldz", []restored.Resident{{ID: id, Name: first + " " + unique}})
		must(err)
		if email != "" {
			if kept, err := creators.LoadEmails(ctx, []restored.Resident{{ID: id, Name: email}}); err != nil || kept != 1 {
				t.Fatalf("address kept = %d, %v", kept, err)
			}
		}
		return id
	}
	register := func(name string) (Account, string, *Hold) {
		t.Helper()
		account, code, held, err := store.Register(ctx, name, "new@example.invalid")
		must(err)
		t.Cleanup(func() { _, _ = db.Exec("DELETE FROM users WHERE id = $1", account.ID) })
		return account, code, held
	}
	const password = "a-long-enough-password"

	if _, _, held := register("Ordinary " + unique); held != nil {
		t.Error("an ordinary name was held")
	}

	// One with an address, whose work is already here.
	julia := resident("Julia", "old@example.invalid")
	_, err = creators.Admit(ctx, "test.oar", "Restored", []restored.Creator{{ID: julia}})
	must(err)
	registered, code, held := register("Julia " + unique)
	if held == nil || held.OldEmail != "old@example.invalid" || held.Grid != "InWorldz" || registered.ID == julia {
		t.Fatalf("held = %+v", held)
	}
	for _, wrong := range []string{"", "nonsense", code} {
		if _, err := store.Verify(ctx, code, wrong, password); !errors.Is(err, ErrHeld) {
			t.Errorf("verified with the resident code %q: %v", wrong, err)
		}
	}
	// The old address alone is not enough either: the account would go to
	// whoever typed the new one.
	if _, err := store.Verify(ctx, held.Code, held.Code, password); !errors.Is(err, ErrInvalidCode) {
		t.Errorf("verified without the new address: %v", err)
	}
	account, err := store.Verify(ctx, code, held.Code, password)
	must(err)
	if account.ID != julia || account.Userid != "julia."+unique || account.Email != "new@example.invalid" ||
		account.Kind != UserKindDefault || !account.Verified {
		t.Errorf("claimed account = %+v", account)
	}
	if signed, err := store.Authenticate(ctx, account.Userid, password); err != nil || signed.ID != julia {
		t.Errorf("signing in = %q, %v", signed.ID, err)
	}
	// The name in other letters is held for nobody now that she is here.
	if _, _, again := register("Ju1ia " + unique); again != nil {
		t.Error("held for a resident who has an account")
	}

	// One with no address waits for an operator.
	curt := resident("Curt", "")
	_, code, held = register("Curt " + unique)
	if held == nil || held.Code != "" {
		t.Fatalf("held = %+v", held)
	}
	if _, err := store.Verify(ctx, code, "", password); !errors.Is(err, ErrHeld) {
		t.Errorf("verified with no code to match: %v", err)
	}
	list, err := store.Held(ctx)
	must(err)
	found := false
	for _, entry := range list {
		found = found || (entry.Userid == "curt."+unique && entry.ResidentID == curt && !entry.HasEmail)
	}
	if !found {
		t.Error("the held registration is not listed")
	}
	if err := store.DecideHeld(ctx, "curt."+unique, "maybe"); err == nil {
		t.Error("an unknown decision was taken")
	}
	must(store.DecideHeld(ctx, "curt."+unique, DecideSame))
	if account, err = store.Verify(ctx, code, "", password); err != nil || account.ID != curt {
		t.Errorf("decided the same person: %q, %v", account.ID, err)
	}

	// Somebody else of the name, and somebody refused.
	dora := resident("Dora", "")
	registered, code, _ = register("Dora " + unique)
	must(store.DecideHeld(ctx, "dora."+unique, DecideNew))
	if account, err = store.Verify(ctx, code, "", password); err != nil || account.ID != registered.ID || account.ID == dora {
		t.Errorf("decided somebody new: %q, %v", account.ID, err)
	}
	resident("Evan", "")
	register("Evan " + unique)
	must(store.DecideHeld(ctx, "evan."+unique, DecideRefuse))
	if err := store.DecideHeld(ctx, "evan."+unique, DecideNew); !errors.Is(err, ErrNotFound) {
		t.Errorf("a refused registration is still there: %v", err)
	}

	// Nor can the name be taken by renaming, though Dora may keep hers.
	resident("Faye", "")
	ordinary, _, _ := register("Another " + unique)
	if _, err := store.UpdateProfile(ctx, ordinary.ID, "Faye "+unique); !errors.Is(err, ErrDisplayNameTaken) {
		t.Errorf("renamed to a resident's name: %v", err)
	}
	// Nor another account's, however it is spelt.
	for _, name := range []string{"Dora " + unique, "D0ra " + unique, "Do-ra " + unique} {
		if _, err := store.UpdateProfile(ctx, ordinary.ID, name); !errors.Is(err, ErrDisplayNameTaken) {
			t.Errorf("renamed to %q: %v", name, err)
		}
	}
	if _, err := store.UpdateProfile(ctx, registered.ID, "DORA "+unique); err != nil {
		t.Errorf("could not keep their own name: %v", err)
	}
}
