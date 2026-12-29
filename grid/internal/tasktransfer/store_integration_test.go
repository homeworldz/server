package tasktransfer

import (
	"context"
	"crypto/rand"
	"database/sql"
	"fmt"
	"os"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/identity"
	"github.com/homeworldz/server/grid/internal/inventory"
	_ "github.com/jackc/pgx/v5/stdlib"
)

func newID(t *testing.T) string {
	t.Helper()
	var b [16]byte
	if _, err := rand.Read(b[:]); err != nil {
		t.Fatal(err)
	}
	b[6], b[8] = b[6]&0x0f|0x40, b[8]&0x3f|0x80
	return fmt.Sprintf("%x-%x-%x-%x-%x", b[0:4], b[4:6], b[6:8], b[8:10], b[10:])
}

// What nobody known here made travels with the zero id for its creator, as
// everything from a region archive does. It can be taken out of an object, and
// goes back to inventory when a rez fails.
func TestPostgresMovesItemsWithoutACreator(t *testing.T) {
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
	user, err := identity.NewPostgresStore(db).CreateUser(ctx,
		fmt.Sprintf("transfer.%d", time.Now().UnixNano()), "integration-password")
	if err != nil {
		t.Fatal(err)
	}
	region, object, folder := newID(t), newID(t), newID(t)
	t.Cleanup(func() {
		for _, table := range []string{"task_inventory_extractions", "inventory_object_rezzes"} {
			_, _ = db.Exec("DELETE FROM "+table+" WHERE user_id = $1", user.ID)
		}
		_, _ = db.Exec("DELETE FROM users WHERE id = $1", user.ID)
	})
	// The top of the inventory will do for the folder.
	if _, err := db.ExecContext(ctx, `INSERT INTO inventory_folders (id,owner_user_id,name,type_default)
		VALUES($1,$2,'My Inventory',8)`, folder, user.ID); err != nil {
		t.Fatal(err)
	}
	const zero = "00000000-0000-0000-0000-000000000000"
	store := NewPostgresStore(db)
	out := PrepareExtraction{ID: newID(t), UserID: user.ID, RegionID: region, ObjectID: object,
		SourceTaskItemID: newID(t), DestinationFolderID: folder, PersonalItemID: newID(t),
		Item: inventory.Item{OwnerUserID: user.ID, CreatorUserID: zero, AssetID: newID(t),
			AssetType: 6, InventoryType: 6, Name: "Crate", BasePermissions: 0x00082000,
			CurrentPermissions: 0x00082000}}
	if _, err := store.PrepareExtraction(ctx, out); err != nil {
		t.Fatal(err)
	}
	if _, err := store.FinalizeExtraction(ctx, out.ID, region); err != nil {
		t.Fatalf("take an item with no known creator: %v", err)
	}
	rez := PrepareObjectRez{ID: newID(t), UserID: user.ID, SourceItemID: out.PersonalItemID,
		RegionID: region, ObjectID: newID(t)}
	if _, err := store.PrepareObjectRez(ctx, rez); err != nil {
		t.Fatal(err)
	}
	if _, err := store.RollbackObjectRez(ctx, rez.ID, region); err != nil {
		t.Fatalf("put back an item with no known creator: %v", err)
	}
	var creator sql.NullString
	if err := db.QueryRowContext(ctx, "SELECT creator_user_id FROM inventory_items WHERE id=$1",
		out.PersonalItemID).Scan(&creator); err != nil || creator.Valid {
		t.Fatalf("creator is %v (%v), want none", creator, err)
	}
}
