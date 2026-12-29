package estate

import (
	"context"
	"database/sql"
	"os"
	"testing"

	"github.com/homeworldz/server/grid/internal/identifier"
	"github.com/homeworldz/server/grid/internal/identity"
	"github.com/homeworldz/server/grid/internal/provisioning"
	_ "github.com/jackc/pgx/v5/stdlib"
)

// Estate names are unique, and every owner is still given an estate.
func TestPostgresEveryOwnerHasAnEstate(t *testing.T) {
	databaseURL := os.Getenv("HOMEWORLDZ_TEST_DATABASE_URL")
	if databaseURL == "" {
		t.Skip("HOMEWORLDZ_TEST_DATABASE_URL is not configured")
	}
	db, err := sql.Open("pgx", databaseURL)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = db.Close() })
	ctx := context.Background()
	store := NewPostgresStore(db)
	seen := map[string]bool{}
	for i := range 2 {
		tag, _ := identifier.NewUUID()
		region, _ := identifier.NewUUID()
		owner, err := identity.NewPostgresStore(db).CreateUser(ctx, "estate"+tag[:8]+".test", "password-for-test")
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { _, _ = db.Exec("DELETE FROM users WHERE id=$1", owner.ID) })
		if _, err := provisioning.NewPostgresStore(db).Create(ctx, provisioning.Region{ID: region,
			Name: "Estate " + tag[:8], OwnerUserID: owner.ID, MapX: 900000 + i, MapY: 900000,
			AccessKey: "test-access-key-" + tag}); err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { _, _ = db.Exec("DELETE FROM provisioned_regions WHERE id=$1", region) })
		est, err := store.ForRegion(ctx, region, owner.ID)
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { _, _ = db.Exec("DELETE FROM estates WHERE id=$1", est.ID) })
		if est.OwnerUserID != owner.ID || seen[est.Name] {
			t.Fatalf("estate %+v after %v", est, seen)
		}
		seen[est.Name] = true
	}
}
