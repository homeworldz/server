package creatorcontent

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"sort"
	"strings"
	"time"

	"github.com/homeworldz/server/grid/internal/identifier"
	"github.com/homeworldz/server/grid/internal/inventory"
	"github.com/homeworldz/server/grid/internal/messages"
	"github.com/homeworldz/server/grid/internal/restored"
	"github.com/homeworldz/server/grid/internal/vault"
)

// KeptFor is how long a removed thing can be put back.
const KeptFor = 30 * 24 * time.Hour

const objectAsset = 6

// Why a thing is not removed unless it is asked for, or at all.
type Reason string

const (
	// Theirs is what the creator owns, which is theirs to delete.
	Theirs Reason = "their own"
	// Worn cannot be taken off somebody.
	Worn Reason = "being worn"
	// Newer was made, taken or put down since the creator had an account here,
	// so nothing shows it to have come from an archive.
	Newer Reason = "not known to be restored; --all includes it"
	// Mixed is somebody else's work that has something of the creator's in it.
	Mixed Reason = "somebody else's, with something of theirs in it; --parts includes it"
)

// Thing is something a creator made, or that holds something they made.
type Thing struct {
	OwnerID string
	Owner   string
	Name    string
	Kind    string
	Place   string
	// LeftFor is why it stays; empty when it goes.
	LeftFor Reason

	region   *Region
	objectID string
	itemID   string
}

// Scope widens what is removed past what is known to be restored.
type Scope struct {
	All   bool
	Parts bool
}

// Found is what a creator has here.
type Found struct {
	CreatorID string
	Name      string
	Things    []Thing
	// Unchecked are the regions that could not be asked, and why.
	Unchecked []string
}

type Finder struct {
	db        *sql.DB
	vault     vault.Store
	regions   regionCaller
	inventory *inventory.PostgresStore
	messages  *messages.PostgresStore
}

func New(db *sql.DB, blobs vault.Store, serviceToken string) *Finder {
	return &Finder{db: db, vault: blobs, regions: newRegionCaller(serviceToken),
		inventory: inventory.NewPostgresStore(db), messages: messages.NewPostgresStore(db)}
}

// creator says who they are, and since when what names them could be new. All of
// it is old for somebody with no account of their own.
func (f *Finder) creator(ctx context.Context, id string) (name string, since time.Time, err error) {
	var kind string
	var created time.Time
	err = f.db.QueryRowContext(ctx, "SELECT COALESCE(NULLIF(display_name, ''), username), kind, created_at FROM users WHERE id = $1", id).
		Scan(&name, &kind, &created)
	if errors.Is(err, sql.ErrNoRows) {
		return "Nobody known here", time.Time{}, nil
	}
	if err != nil {
		return "", time.Time{}, fmt.Errorf("find the creator: %w", err)
	}
	if kind != "restored" {
		since = created
	}
	return restored.Shown(name), since, nil
}

func (f *Finder) listRegions(ctx context.Context) ([]Region, error) {
	rows, err := f.db.QueryContext(ctx, `
		SELECT COALESCE(p.id, r.id), COALESCE(p.name, r.name), COALESCE(p.owner_user_id::text, ''),
		       CASE WHEN r.lease_expires_at > now() THEN r.public_endpoint ELSE '' END
		FROM provisioned_regions p FULL JOIN regions r ON r.id = p.id
		WHERE COALESCE(p.enabled, true) OR r.lease_expires_at > now()
		ORDER BY 2`)
	if err != nil {
		return nil, fmt.Errorf("list regions: %w", err)
	}
	defer rows.Close()
	var list []Region
	for rows.Next() {
		var region Region
		if err := rows.Scan(&region.ID, &region.Name, &region.OwnerID, &region.Endpoint); err != nil {
			return nil, fmt.Errorf("scan region: %w", err)
		}
		list = append(list, region)
	}
	return list, rows.Err()
}

// Find looks in every running region and every inventory.
func (f *Finder) Find(ctx context.Context, creatorID string, scope Scope) (Found, error) {
	name, since, err := f.creator(ctx, creatorID)
	if err != nil {
		return Found{}, err
	}
	found := Found{CreatorID: creatorID, Name: name}
	why := func(ownerID string, created time.Time, mixed, worn bool) Reason {
		switch {
		case ownerID == creatorID:
			return Theirs
		case worn:
			return Worn
		case mixed && !scope.Parts:
			return Mixed
		case !scope.All && !since.IsZero() && !created.Before(since):
			return Newer
		}
		return ""
	}
	regions, err := f.listRegions(ctx)
	if err != nil {
		return Found{}, err
	}
	for _, region := range regions {
		if region.Endpoint == "" {
			found.Unchecked = append(found.Unchecked, region.Name+": not running")
			continue
		}
		var answer struct {
			Objects *[]regionObject `json:"objects"`
		}
		if err := f.regions.call(ctx, region, "GET", creatorID, nil, &answer); err != nil {
			found.Unchecked = append(found.Unchecked, region.Name+": "+err.Error())
			continue
		}
		if answer.Objects == nil {
			found.Unchecked = append(found.Unchecked, region.Name+": its answer cannot be read")
			continue
		}
		for _, object := range *answer.Objects {
			place := fmt.Sprintf("%s at %d, %d, %d", region.Name, object.Position[0], object.Position[1], object.Position[2])
			goes := false
			if object.TheirParts > 0 {
				thing := Thing{OwnerID: object.OwnerID, Name: object.Name, Place: place, region: &region,
					objectID: object.ObjectID, Kind: "object"}
				if object.CreatorID != creatorID {
					thing.Kind = fmt.Sprintf("object, %d of %d parts theirs", object.TheirParts, object.Parts)
				}
				thing.LeftFor = why(object.OwnerID, time.Unix(object.Created, 0), object.CreatorID != creatorID, object.Worn)
				goes = thing.LeftFor == ""
				found.Things = append(found.Things, thing)
			}
			if goes {
				continue // and what is in it with it
			}
			for _, item := range object.Items {
				found.Things = append(found.Things, Thing{OwnerID: object.OwnerID, Name: item.Name,
					Kind: kindOf(item.AssetType), Place: fmt.Sprintf("inside %q, %s", object.Name, place),
					LeftFor: why(object.OwnerID, time.Unix(item.Created, 0), false, object.Worn),
					region:  &region, objectID: item.ObjectID, itemID: item.ItemID})
			}
		}
	}
	if err := f.findInInventories(ctx, creatorID, &found, why); err != nil {
		return Found{}, err
	}
	names := map[string]string{}
	for index := range found.Things {
		thing := &found.Things[index]
		if _, known := names[thing.OwnerID]; !known {
			owner, _, err := f.creator(ctx, thing.OwnerID)
			if err != nil {
				return Found{}, err
			}
			names[thing.OwnerID] = owner
		}
		thing.Owner = names[thing.OwnerID]
	}
	return found, nil
}

func (f *Finder) findInInventories(ctx context.Context, creatorID string, found *Found,
	why func(string, time.Time, bool, bool) Reason) error {
	rows, err := f.db.QueryContext(ctx, `
		SELECT i.id, i.owner_user_id, i.name, i.asset_type, i.asset_id, i.created_at,
		       COALESCE(i.creator_user_id = $1, false)
		FROM inventory_items i
		WHERE i.creator_user_id = $1 OR i.asset_type = $2
		ORDER BY i.owner_user_id, i.name, i.id`, creatorID, objectAsset)
	if err != nil {
		return fmt.Errorf("look through inventories: %w", err)
	}
	type item struct {
		id, ownerID, name, assetID string
		assetType                  int
		created                    time.Time
		theirs                     bool
	}
	var items []item
	for rows.Next() {
		var i item
		if err := rows.Scan(&i.id, &i.ownerID, &i.name, &i.assetType, &i.assetID, &i.created, &i.theirs); err != nil {
			rows.Close()
			return fmt.Errorf("scan inventory item: %w", err)
		}
		items = append(items, i)
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return fmt.Errorf("look through inventories: %w", err)
	}
	holds := map[string]bool{}
	for _, i := range items {
		kind := kindOf(i.assetType)
		if !i.theirs {
			held, err := f.holds(ctx, i.assetID, creatorID, holds)
			if err != nil {
				return err
			}
			if !held {
				continue
			}
			kind += " with something of theirs in it"
		}
		found.Things = append(found.Things, Thing{OwnerID: i.ownerID, Name: i.name, Kind: kind,
			Place: "inventory", LeftFor: why(i.ownerID, i.created, !i.theirs, false), itemID: i.id})
	}
	return nil
}

// holds reads whether an object in the vault has a part or an item of theirs in
// it, at any depth.
func (f *Finder) holds(ctx context.Context, assetID, creatorID string, known map[string]bool) (bool, error) {
	if answer, seen := known[assetID]; seen {
		return answer, nil
	}
	known[assetID] = false // for one that is somehow inside itself
	var blobID string
	err := f.db.QueryRowContext(ctx, "SELECT blob_id FROM assets WHERE asset_id = $1", assetID).Scan(&blobID)
	if errors.Is(err, sql.ErrNoRows) {
		return false, nil
	}
	if err != nil {
		return false, fmt.Errorf("find object %s: %w", assetID, err)
	}
	stored, _, err := f.vault.Open(ctx, blobID)
	if errors.Is(err, vault.ErrNotFound) || errors.Is(err, vault.ErrInvalid) {
		return false, nil
	}
	if err != nil {
		return false, err
	}
	content, err := io.ReadAll(stored)
	stored.Close()
	if err != nil {
		return false, fmt.Errorf("read object %s: %w", assetID, err)
	}
	type part struct {
		CreatorID     string `json:"creatorId"`
		TaskInventory []struct {
			CreatorID string `json:"creatorId"`
			AssetID   string `json:"assetId"`
			AssetType int    `json:"assetType"`
		} `json:"taskInventory"`
	}
	var object struct {
		part
		Parts []part `json:"parts"`
	}
	if json.Unmarshal(content, &object) != nil {
		return false, nil // not an object of ours, such as one the library came with
	}
	for _, p := range append(object.Parts, object.part) {
		if p.CreatorID == creatorID {
			known[assetID] = true
			return true, nil
		}
		for _, item := range p.TaskInventory {
			inside := item.CreatorID == creatorID
			if !inside && item.AssetType == objectAsset {
				if inside, err = f.holds(ctx, item.AssetID, creatorID, known); err != nil {
					return false, err
				}
			}
			if inside {
				known[assetID] = true
				return true, nil
			}
		}
	}
	return false, nil
}

func kindOf(assetType int) string {
	names := map[int]string{0: "texture", 1: "sound", 3: "landmark", 5: "clothing", 6: "object", 7: "notecard",
		10: "script", 13: "body part", 20: "animation", 21: "gesture", 49: "mesh", 57: "material"}
	if name, known := names[assetType]; known {
		return name
	}
	return "item"
}

// Remove takes away everything in found that is not left for a reason. It says
// what it does as it goes. The owner of a region hears what is about to go from
// it before anything does, and whoever lost something hears when it has gone.
func (f *Finder) Remove(ctx context.Context, found Found, say func(string)) (removed int, err error) {
	byRegion := map[string][]Thing{}
	regions := map[string]*Region{}
	var order []string
	var inventories []Thing
	for _, thing := range found.Things {
		switch {
		case thing.LeftFor != "":
		case thing.region == nil:
			inventories = append(inventories, thing)
		default:
			id := thing.region.ID
			if regions[id] == nil {
				regions[id] = thing.region
				order = append(order, id)
			}
			byRegion[id] = append(byRegion[id], thing)
		}
	}
	gone := map[string][]Thing{}
	failed := 0
	take := func(thing Thing, tell bool) {
		if err := f.remove(ctx, found.CreatorID, thing); err != nil {
			failed++
			say(fmt.Sprintf("LEFT %q, %s: %v", thing.Name, thing.Place, err))
			return
		}
		removed++
		if tell {
			gone[thing.OwnerID] = append(gone[thing.OwnerID], thing)
		}
	}
	for _, id := range order {
		region := regions[id]
		if region.OwnerID == "" {
			say(region.Name + " has no owner to tell.")
		} else if err := f.tell(ctx, region.OwnerID, fmt.Sprintf(
			"%s has asked for their work to be removed from Homeworldz. This is about to go from your region %s. "+
				"It does not mean that you did anything wrong. Questions: support@homeworldz.com",
			found.Name, region.Name), byRegion[id]); err != nil {
			failed += len(byRegion[id])
			say(fmt.Sprintf("LEFT everything in %s, as its owner could not be told: %v", region.Name, err))
			continue
		}
		for _, thing := range byRegion[id] {
			// They have just been told of it.
			take(thing, thing.OwnerID != region.OwnerID)
		}
	}
	for _, thing := range inventories {
		take(thing, true)
	}
	owners := make([]string, 0, len(gone))
	for owner := range gone {
		owners = append(owners, owner)
	}
	sort.Strings(owners)
	for _, owner := range owners {
		if err := f.tell(ctx, owner, fmt.Sprintf(
			"%s has asked for their work to be removed from Homeworldz, so these are no longer yours. "+
				"It does not mean that you did anything wrong. Questions: support@homeworldz.com",
			found.Name), gone[owner]); err != nil {
			failed++
			say(fmt.Sprintf("%s could not be told: %v", gone[owner][0].Owner, err))
		}
	}
	if failed > 0 {
		return removed, errors.New("not everything could be done")
	}
	return removed, nil
}

// tell leaves somebody a message with a list, from the grid's own account, in as
// many pieces as it takes.
func (f *Finder) tell(ctx context.Context, userID, text string, things []Thing) error {
	const longest = 1000
	pieces := []string{text}
	for _, thing := range things {
		line := fmt.Sprintf("\n- %s (%s), %s", shorten(thing.Name), thing.Kind, shorten(thing.Place))
		if len(pieces[len(pieces)-1])+len(line) > longest {
			pieces = append(pieces, "")
		}
		pieces[len(pieces)-1] += line
	}
	const most = 20
	if len(pieces) > most {
		pieces = append(pieces[:most], "There is more. Ask support@homeworldz.com for the whole list.")
	}
	for _, piece := range pieces {
		if _, err := f.messages.Create(ctx, inventory.LibraryOwnerID, userID, strings.TrimPrefix(piece, "\n")); err != nil {
			return err
		}
	}
	return nil
}

func shorten(text string) string {
	if runes := []rune(text); len(runes) > 100 {
		return string(runes[:100]) + "..."
	}
	return text
}

// remove takes one thing away once a copy of it is kept.
func (f *Finder) remove(ctx context.Context, creatorID string, thing Thing) error {
	id, err := identifier.NewUUID()
	if err != nil {
		return err
	}
	if thing.region == nil {
		return f.removeItem(ctx, id, creatorID, thing)
	}
	which := map[string]string{"creatorId": creatorID, "objectId": thing.objectID, "itemId": thing.itemID}
	var copied regionCopy
	if err := f.regions.call(ctx, *thing.region, "POST", "copy", which, &copied); err != nil {
		return err
	}
	name := strings.TrimSpace(copied.Name)
	if name == "" {
		name = "Object"
	}
	if _, err := f.db.ExecContext(ctx, `
		INSERT INTO removed_content (id, requested_by, owner_user_id, creator_user_id, region_id, object_id,
			place, asset_id, asset_type, inventory_type, name, description, flags, base_permissions,
			current_permissions, everyone_permissions, next_permissions, created_at)
		VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, to_timestamp($18))`,
		id, creatorID, copied.OwnerID, copied.CreatorID, thing.region.ID, thing.objectID, thing.Place,
		copied.AssetID, copied.AssetType, copied.InventoryType, name, copied.Description, copied.Flags,
		copied.BasePermissions, copied.CurrentPermissions, copied.EveryonePermissions, copied.NextPermissions,
		copied.Created); err != nil {
		return fmt.Errorf("keep a copy: %w", err)
	}
	if err := f.regions.call(ctx, *thing.region, "POST", "remove", which, nil); err != nil {
		// It may have gone even so, if only the answer was lost; the copy stays
		// and is found with --kept.
		return fmt.Errorf("its copy %s is kept, but the region says: %w", id, err)
	}
	return nil
}

func (f *Finder) removeItem(ctx context.Context, id, creatorID string, thing Thing) error {
	tx, err := f.db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback() //nolint:errcheck // no-op after Commit
	var folder string
	err = tx.QueryRowContext(ctx, `
		INSERT INTO removed_content (id, requested_by, owner_user_id, creator_user_id, folder_id, place,
			asset_id, asset_type, inventory_type, name, description, flags, base_permissions,
			current_permissions, everyone_permissions, next_permissions, created_at)
		SELECT $1, $2, owner_user_id, creator_user_id, folder_id, 'inventory', asset_id, asset_type,
			inventory_type, name, description, flags, base_permissions, current_permissions,
			everyone_permissions, next_permissions, created_at
		FROM inventory_items WHERE id = $3 AND owner_user_id = $4 FOR UPDATE
		RETURNING folder_id`, id, creatorID, thing.itemID, thing.OwnerID).Scan(&folder)
	if errors.Is(err, sql.ErrNoRows) {
		return errors.New("it is no longer there")
	}
	if err != nil {
		return fmt.Errorf("keep a copy: %w", err)
	}
	if _, err := tx.ExecContext(ctx, "DELETE FROM inventory_items WHERE id = $1", thing.itemID); err != nil {
		return fmt.Errorf("remove the item: %w", err)
	}
	if _, err := tx.ExecContext(ctx, `
		UPDATE inventory_folders SET version = version + 1, updated_at = now() WHERE id = $1`, folder); err != nil {
		return fmt.Errorf("update its folder: %w", err)
	}
	return tx.Commit()
}

// Kept is a removed thing that can still be put back.
type Kept struct {
	ID      string
	Name    string
	Kind    string
	Owner   string
	Place   string
	Removed time.Time
}

// ListKept lists what was removed at a creator's request in the last 30 days.
func (f *Finder) ListKept(ctx context.Context, creatorID string) ([]Kept, error) {
	rows, err := f.db.QueryContext(ctx, `
		SELECT c.id, c.name, c.asset_type, COALESCE(NULLIF(u.display_name, ''), u.username), c.place, c.removed_at
		FROM removed_content c JOIN users u ON u.id = c.owner_user_id
		WHERE c.requested_by = $1 AND c.removed_at > $2 ORDER BY c.removed_at, c.name`,
		creatorID, time.Now().Add(-KeptFor))
	if err != nil {
		return nil, fmt.Errorf("list what is kept: %w", err)
	}
	defer rows.Close()
	var list []Kept
	for rows.Next() {
		var kept Kept
		var assetType int
		if err := rows.Scan(&kept.ID, &kept.Name, &assetType, &kept.Owner, &kept.Place, &kept.Removed); err != nil {
			return nil, fmt.Errorf("scan what is kept: %w", err)
		}
		kept.Kind = kindOf(assetType)
		list = append(list, kept)
	}
	return list, rows.Err()
}

// PutBack gives a removed thing back to its owner's inventory: to the folder it
// was in, or to Lost and Found if that has gone or it was in a region.
func (f *Finder) PutBack(ctx context.Context, creatorID, keptID string) error {
	var owner string
	if err := f.db.QueryRowContext(ctx, `
		SELECT owner_user_id FROM removed_content WHERE id = $1 AND requested_by = $2`, keptID, creatorID).
		Scan(&owner); errors.Is(err, sql.ErrNoRows) {
		return errors.New("nothing is kept by that id for them")
	} else if err != nil {
		return fmt.Errorf("find what is kept: %w", err)
	}
	if _, err := f.inventory.EnsureSystemFolders(ctx, owner); err != nil {
		return err
	}
	tx, err := f.db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback() //nolint:errcheck // no-op after Commit
	const lostAndFound = 16
	var folder string
	if err := tx.QueryRowContext(ctx, `
		INSERT INTO inventory_items (id, owner_user_id, creator_user_id, folder_id, asset_id, asset_type,
			inventory_type, name, description, flags, base_permissions, current_permissions,
			everyone_permissions, next_permissions, created_at)
		SELECT c.id, c.owner_user_id, (SELECT id FROM users WHERE id = c.creator_user_id),
			(SELECT id FROM inventory_folders WHERE owner_user_id = c.owner_user_id
			   AND (id = c.folder_id OR type_default = $2) ORDER BY id = c.folder_id DESC NULLS LAST LIMIT 1),
			c.asset_id, c.asset_type, c.inventory_type, c.name, c.description, c.flags, c.base_permissions,
			c.current_permissions, c.everyone_permissions, c.next_permissions, c.created_at
		FROM removed_content c WHERE c.id = $1 RETURNING folder_id`, keptID, lostAndFound).Scan(&folder); err != nil {
		return fmt.Errorf("put it back: %w", err)
	}
	for _, step := range []struct{ query, id string }{
		{"DELETE FROM removed_content WHERE id = $1", keptID},
		{"UPDATE inventory_folders SET version = version + 1, updated_at = now() WHERE id = $1", folder},
	} {
		if _, err := tx.ExecContext(ctx, step.query, step.id); err != nil {
			return fmt.Errorf("put it back: %w", err)
		}
	}
	return tx.Commit()
}

// Forget drops what has been kept for its 30 days.
func Forget(ctx context.Context, db *sql.DB) (int64, error) {
	result, err := db.ExecContext(ctx, "DELETE FROM removed_content WHERE removed_at <= $1", time.Now().Add(-KeptFor))
	if err != nil {
		return 0, fmt.Errorf("forget removed content: %w", err)
	}
	return result.RowsAffected()
}
