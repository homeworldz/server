package creatorcontent

import (
	"bytes"
	"context"
	"crypto/sha256"
	"database/sql"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/identifier"
	"github.com/homeworldz/server/grid/internal/inventory"
	"github.com/homeworldz/server/grid/internal/vault"
	_ "github.com/jackc/pgx/v5/stdlib"
)

// Somebody's work is found in a region and in inventories, only what was
// restored goes, everybody hears of it, and it can be put back.
func TestFindRemoveAndPutBack(t *testing.T) {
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
	defer cancel()
	exec := func(query string, arguments ...any) {
		t.Helper()
		if _, err := db.ExecContext(ctx, query, arguments...); err != nil {
			t.Fatalf("%s: %v", query, err)
		}
	}
	newID := func() string {
		t.Helper()
		id, err := identifier.NewUUID()
		if err != nil {
			t.Fatal(err)
		}
		return id
	}
	user := func(name string) string {
		t.Helper()
		id := newID()
		exec("INSERT INTO users (id, username, password_hash, created_at) VALUES ($1, $2, 'x', '2026-06-01')", id, name+"."+id[:8])
		t.Cleanup(func() {
			_, _ = db.Exec("DELETE FROM instant_messages WHERE to_user_id = $1", id)
			_, _ = db.Exec("DELETE FROM users WHERE id = $1", id)
		})
		return id
	}
	// Julia has an account since June: what is older came from an archive.
	julia, owner, landlord := user("julia"), user("owner"), user("landlord")
	const old, recent = "2012-03-04", "2026-07-08"

	blobs, err := vault.NewPostgresStore(db, t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	asset := func(content string) string {
		t.Helper()
		sum := sha256.Sum256([]byte(content))
		id := newID()
		exec("INSERT INTO blobs (blob_id, byte_length, checksum, checksum_algorithm) VALUES ($1, $2, $3, 'sha256')",
			id, len(content), hex.EncodeToString(sum[:]))
		exec("INSERT INTO assets (asset_id, blob_id, creator_user_id) VALUES ($1, $1, $2)", id, owner)
		t.Cleanup(func() {
			_, _ = db.Exec("DELETE FROM assets WHERE asset_id = $1", id)
			_, _ = db.Exec("DELETE FROM vault_blobs WHERE blob_id = $1", id)
			_, _ = db.Exec("DELETE FROM blobs WHERE blob_id = $1", id)
		})
		if _, err := blobs.Ingest(ctx, id, bytes.NewReader([]byte(content))); err != nil {
			t.Fatal(err)
		}
		return id
	}
	folders := map[string]string{}
	for _, id := range []string{julia, owner} {
		made, err := inventory.NewPostgresStore(db).EnsureSystemFolders(ctx, id)
		if err != nil {
			t.Fatal(err)
		}
		for _, folder := range made {
			folders[id+fmt.Sprint(folder.TypeDefault)] = folder.ID
		}
	}
	item := func(ownerID, creatorID, name, assetID string, assetType int, created string) string {
		t.Helper()
		id := newID()
		exec(`INSERT INTO inventory_items (id, owner_user_id, creator_user_id, folder_id, asset_id, asset_type,
			inventory_type, name, base_permissions, created_at) VALUES ($1, $2, $3, $4, $5, $6, $6, $7, 32768, $8)`,
			id, ownerID, creatorID, folders[ownerID+"6"], assetID, assetType, name, created)
		return id
	}
	nested := asset(fmt.Sprintf(`{"format":"homeworldz-object-v1","creatorId":%q,"unique":%q}`, julia, julia))
	// Her texture is known by an item of it; one that somebody else has an item
	// of is not hers, whatever hers says; and one the region knows better about.
	wall, disputed, regional, unknown := newID(), newID(), newID(), newID()
	made := asset(`{"format":"homeworldz-object-v1","without":"her work ` + julia + `"}`)
	box := asset(fmt.Sprintf(`{"format":"homeworldz-linkset-v1","parts":[{"creatorId":%q,"taskInventory":[{"creatorId":%q,"assetId":%q,"assetType":6}]}]}`,
		owner, owner, nested))
	plain := asset(fmt.Sprintf(`{"format":"homeworldz-object-v1","creatorId":%q,"taskInventory":[]}`, owner))
	hat := item(owner, julia, "Old Hat", nested, 6, old)
	item(owner, julia, "New Hat", nested, 6, recent)
	item(owner, owner, "Box", box, 6, old)
	item(owner, owner, "Plain", plain, 6, old)
	item(julia, julia, "Her Own", nested, 6, old)
	item(julia, julia, "Wall", wall, 0, old)
	item(julia, julia, "Disputed", disputed, 0, old)
	item(owner, landlord, "Disputed Too", disputed, 0, old)
	item(julia, julia, "Regional", regional, 0, old)
	item(julia, julia, "Too New", newID(), 0, recent)
	unnamed := item(owner, julia, "Unnamed", wall, 0, old)
	exec("UPDATE inventory_items SET creator_user_id = NULL WHERE id = $1", unnamed)

	// The region holds a chair of hers, a table with her script in it, and a hat
	// of hers that somebody is wearing.
	chair, table, script, worn, house := newID(), newID(), newID(), newID(), newID()
	var asked []string
	region := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Authorization") != "Bearer secret" {
			w.WriteHeader(http.StatusUnauthorized)
			return
		}
		action := strings.TrimPrefix(r.URL.Path, "/api/v1/creator-content/")
		when, _ := time.Parse("2006-01-02", old)
		if r.Method == http.MethodGet {
			if action != julia {
				t.Errorf("asked for %s", action)
			}
			_ = json.NewEncoder(w).Encode(map[string]any{"objects": []regionObject{
				{ObjectID: chair, Name: "Chair", OwnerID: owner, CreatorID: julia, Parts: 2, TheirParts: 2, Created: when.Unix(),
					Items: []regionItem{{ObjectID: chair, ItemID: newID(), Name: "Goes with it", AssetType: 7, Created: when.Unix()}}},
				{ObjectID: table, Name: "Table", OwnerID: owner, CreatorID: owner, Parts: 1,
					Items: []regionItem{{ObjectID: table, ItemID: script, Name: "Script", AssetType: 10, Created: when.Unix()}}},
				{ObjectID: worn, Name: "Worn", OwnerID: owner, CreatorID: julia, Worn: true, Parts: 1, TheirParts: 1, Created: when.Unix()},
			}})
			return
		}
		var which work
		_ = json.NewDecoder(r.Body).Decode(&which)
		if action == "uses" {
			if !strings.Contains(strings.Join(which.Assets, " "), wall) || strings.Contains(strings.Join(which.Assets, " "), disputed) {
				t.Errorf("asked where these are used: %v", which.Assets)
			}
			uses := map[string]any{"objects": []map[string]any{{"objectId": house, "name": "House", "ownerId": owner,
				"textures": 2, "prims": 1, "shown": []string{unknown, wall}}}, "disputed": []string{}}
			if strings.Contains(strings.Join(which.Assets, " "), regional) {
				uses["disputed"] = []string{regional}
			}
			_ = json.NewEncoder(w).Encode(uses)
			return
		}
		if action == "asset" {
			answer := map[string]any{"assetId": which.AssetID, "inside": 1}
			if which.AssetID != box || which.Prims != "yes" {
				t.Errorf("asked to look into %+v", which)
			}
			if which.Make == "yes" {
				answer["assetId"] = made
			}
			_ = json.NewEncoder(w).Encode(answer)
			return
		}
		asked = append(asked, action+" "+which.ObjectID+which.ItemID)
		var kept, told int
		_ = db.QueryRow("SELECT count(*) FROM removed_content WHERE object_id = $1", which.ObjectID).Scan(&kept)
		_ = db.QueryRow("SELECT count(*) FROM instant_messages WHERE to_user_id = $1", landlord).Scan(&told)
		if told == 0 {
			t.Error("the region was asked before its owner was told")
		}
		if action == "remove" || action == "blank" {
			if kept != 1 {
				t.Error("removed before a copy was kept")
			}
			_, _ = w.Write([]byte("{}"))
			return
		}
		_ = json.NewEncoder(w).Encode(regionCopy{AssetID: nested, CreatorID: julia, OwnerID: owner,
			Name: "Chair or script", AssetType: 6, InventoryType: 6, BasePermissions: 32768, Created: when.Unix()})
	}))
	defer region.Close()
	place := func(name, endpoint string, x int) {
		id := newID()
		exec(`INSERT INTO provisioned_regions (id, name, owner_user_id, grid_x, grid_y, access_key_hash)
			VALUES ($1, $2, $3, $4, 987654, decode(repeat('00', 32), 'hex'))`, id, name+" "+id[:8], landlord, x)
		t.Cleanup(func() {
			_, _ = db.Exec("DELETE FROM regions WHERE id = $1", id)
			_, _ = db.Exec("DELETE FROM provisioned_regions WHERE id = $1", id)
		})
		if endpoint != "" {
			exec(`INSERT INTO regions (id, name, grid_x, grid_y, public_endpoint, lease_expires_at)
				VALUES ($1, $2, $3, 987654, $4, now() + interval '1 minute')`, id, name, x, endpoint)
		}
	}
	place("Awake", region.URL, 987001)
	place("Asleep", "", 987002)

	finder := New(db, blobs, "secret")
	reasons := func(found Found) string {
		var list []string
		for _, thing := range found.Things {
			list = append(list, thing.Name+"="+string(thing.LeftFor))
		}
		return strings.Join(list, "|")
	}
	found, err := finder.Find(ctx, julia, Scope{})
	if err != nil {
		t.Fatal(err)
	}
	for _, want := range []string{"Chair=|", "Script=|", "Worn=" + string(Worn), "Old Hat=", "New Hat=" + string(Newer),
		"Box=|", "House=|", "Unnamed=|", "Her Own=" + string(Theirs)} {
		if !strings.Contains(reasons(found)+"|", want) {
			t.Errorf("%q is not in %s", want, reasons(found))
		}
	}
	if strings.Contains(reasons(found), "Plain") || strings.Contains(reasons(found), "Goes with it") || len(found.Things) != 13 {
		t.Errorf("found = %s", reasons(found))
	}
	if !strings.Contains(strings.Join(found.Unchecked, "|"), "Asleep") {
		t.Errorf("unchecked = %v", found.Unchecked)
	}
	// Wall alone: Disputed by an inventory, Regional by the region.
	if found.Assets != 1 || found.Disputed != 2 || found.Uncredited != 1 {
		t.Errorf("assets %d, disputed %d, uncredited %d", found.Assets, found.Disputed, found.Uncredited)
	}
	wide, err := finder.Find(ctx, julia, Scope{All: true, Assets: []string{unknown}})
	if err != nil {
		t.Fatal(err)
	}
	for _, thing := range wide.Things {
		if (thing.LeftFor != "") != (thing.Name == "Worn" || thing.OwnerID == julia) {
			t.Errorf("with everything asked for, %s is left for %q", thing.Name, thing.LeftFor)
		}
	}
	if len(asked) != 0 {
		t.Errorf("finding changed something: %v", asked)
	}

	removed, err := finder.Remove(ctx, found, func(line string) { t.Log(line) })
	if err != nil || removed != 6 {
		t.Fatalf("removed %d, %v", removed, err)
	}
	if got := strings.Join(asked, "|"); got != "copy "+house+"|blank "+house+"|copy "+chair+"|remove "+chair+"|copy "+table+script+"|remove "+table+script {
		t.Errorf("asked = %s", got)
	}
	inInventory := func(name string) (count int) {
		_ = db.QueryRow("SELECT count(*) FROM inventory_items WHERE owner_user_id = $1 AND name = $2", owner, name).Scan(&count)
		return count
	}
	if inInventory("Old Hat") != 0 || inInventory("New Hat") != 1 || inInventory("Box") != 1 || inInventory("Unnamed") != 0 {
		t.Error("the wrong items went")
	}
	var now string
	if err := db.QueryRow("SELECT asset_id FROM inventory_items WHERE owner_user_id = $1 AND name = 'Box'", owner).Scan(&now); err != nil || now != made {
		t.Errorf("the box is now %s, %v", now, err)
	}
	message := func(id string) (text string) {
		_ = db.QueryRow("SELECT string_agg(message, ' ') FROM instant_messages WHERE to_user_id = $1", id).Scan(&text)
		return text
	}
	if text := message(landlord); !strings.Contains(text, "Chair") || !strings.Contains(text, "Script") || !strings.Contains(text, "without 1 part, 2 textures") || strings.Contains(text, "Old Hat") {
		t.Errorf("the region's owner was told %q", text)
	}
	if text := message(owner); !strings.Contains(text, "Chair") || !strings.Contains(text, "Old Hat") || strings.Contains(text, "New Hat") {
		t.Errorf("their owner was told %q", text)
	}

	kept, err := finder.ListKept(ctx, julia)
	if err != nil || len(kept) != 6 {
		t.Fatalf("kept %d, %v", len(kept), err)
	}
	if err := finder.PutBack(ctx, owner, kept[0].ID); err == nil {
		t.Error("put back for somebody who had not asked")
	}
	for _, thing := range kept {
		if err := finder.PutBack(ctx, julia, thing.ID); err != nil {
			t.Fatal(err)
		}
	}
	if inInventory("Box") != 2 {
		t.Error("the box as it was did not come back beside the plain one")
	}
	var folder, created string
	if err := db.QueryRow(`SELECT folder_id, to_char(created_at, 'YYYY-MM-DD') FROM inventory_items
		WHERE owner_user_id = $1 AND name = 'Old Hat'`, owner).Scan(&folder, &created); err != nil || folder != folders[owner+"6"] || created != old {
		t.Errorf("the hat came back to %s dated %s, %v", folder, created, err)
	}
	if err := db.QueryRow(`SELECT folder_id FROM inventory_items WHERE owner_user_id = $1 AND name = 'Chair or script' LIMIT 1`, owner).
		Scan(&folder); err != nil || folder != folders[owner+"16"] {
		t.Errorf("the chair came back to %s, %v", folder, err)
	}
	if kept, err := finder.ListKept(ctx, julia); err != nil || len(kept) != 0 {
		t.Errorf("still kept: %d, %v", len(kept), err)
	}

	// And after 30 days there is nothing to put back.
	thing := Thing{OwnerID: owner, Name: "Old Hat", Place: "inventory", assetID: nested}
	if err := db.QueryRow("SELECT id FROM inventory_items WHERE owner_user_id = $1 AND name = 'Old Hat'", owner).Scan(&thing.itemID); err != nil || thing.itemID == hat {
		t.Fatalf("hat = %s, %v", thing.itemID, err)
	}
	if err := finder.remove(ctx, found, thing); err != nil {
		t.Fatal(err)
	}
	if _, err := Forget(ctx, db); err != nil {
		t.Fatal(err)
	}
	if kept, _ := finder.ListKept(ctx, julia); len(kept) != 1 {
		t.Errorf("forgotten too soon: %d", len(kept))
	}
	exec("UPDATE removed_content SET removed_at = now() - interval '31 days' WHERE requested_by = $1", julia)
	if count, err := Forget(ctx, db); err != nil || count < 1 {
		t.Errorf("forgot %d, %v", count, err)
	}
}
