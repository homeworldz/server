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

	"github.com/homeworldz/server/grid/internal/assetrefs"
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
)

// Thing is something a creator made, or that holds something they made.
type Thing struct {
	OwnerID string
	Owner   string
	Name    string
	Kind    string
	Place   string
	// Blanked is what is taken out of it, when somebody else made it: it stays
	// without that. Empty for what goes whole.
	Blanked string
	// LeftFor is why it stays as it is; empty when it is dealt with.
	LeftFor Reason

	region   *Region
	objectID string
	itemID   string
	assetID  string
	prims    bool // for an inventory item, whether parts by them go
}

// Scope says what is theirs past what the grid can tell.
type Scope struct {
	// All includes what is not known to have been restored.
	All bool
	// Assets are textures, meshes and sounds they say are theirs.
	Assets []string
}

// Found is what a creator has here.
type Found struct {
	CreatorID string
	Name      string
	Things    []Thing
	// Unchecked are the regions that could not be asked, and why.
	Unchecked []string
	// Assets is how many textures, meshes, sounds and materials are known to be
	// theirs, besides what they uploaded here, Disputed how many were left out because something here says that
	// they are somebody else's, and Uncredited how many more are shown by the
	// things to be blanked without anything saying whose they are.
	Assets     int
	Disputed   int
	Uncredited int

	work  work
	maker *Region // which looks into and changes objects in inventories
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
		       CASE WHEN r.lease_expires_at > now() THEN r.public_endpoint ELSE '' END,
		       COALESCE(p.kind = 'grid', false)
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
		if err := rows.Scan(&region.ID, &region.Name, &region.OwnerID, &region.Endpoint, &region.Ours); err != nil {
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
	found := Found{CreatorID: creatorID, Name: name, work: work{CreatorID: creatorID}}
	if !scope.All && !since.IsZero() {
		found.work.Before = since.Unix()
	}
	restored := func(created time.Time) bool { return found.work.Before == 0 || created.Before(since) }
	why := func(ownerID string, created time.Time, worn bool) Reason {
		switch {
		case ownerID == creatorID:
			return Theirs
		case worn:
			return Worn
		case !restored(created):
			return Newer
		}
		return ""
	}
	regions, err := f.listRegions(ctx)
	if err != nil {
		return Found{}, err
	}
	assets := map[string]bool{}
	for _, id := range scope.Assets {
		assets[strings.ToLower(id)] = true
	}
	// What an item of theirs is of, is theirs wherever else it is.
	credit := func(assetID string, assetType int, created time.Time) {
		if shownTypes[assetType] && restored(created) {
			assets[assetID] = true
		}
	}

	type answered struct {
		region  *Region
		objects []regionObject
	}
	var running []answered
	for index := range regions {
		region := &regions[index]
		if region.Endpoint == "" {
			found.Unchecked = append(found.Unchecked, region.Name+": not running")
			continue
		}
		var answer struct {
			Objects *[]regionObject `json:"objects"`
		}
		err := f.regions.call(ctx, *region, "GET", creatorID, nil, &answer)
		if err == nil && answer.Objects == nil {
			err = errors.New("its answer cannot be read")
		}
		if err != nil {
			found.Unchecked = append(found.Unchecked, region.Name+": "+err.Error())
			continue
		}
		running = append(running, answered{region, *answer.Objects})
		for _, object := range *answer.Objects {
			for _, item := range object.Items {
				credit(item.AssetID, item.AssetType, time.Unix(item.Created, 0))
			}
		}
	}
	items, err := f.readInventories(ctx, creatorID, credit)
	if err != nil {
		return Found{}, err
	}
	if err := f.creditRemoved(ctx, creatorID, credit); err != nil {
		return Found{}, err
	}
	everywhere(assets)
	claimed := len(assets)
	if err := f.dropDisputed(ctx, creatorID, assets); err != nil {
		return Found{}, err
	}
	found.Assets = len(assets)
	if err := f.creditUploads(ctx, creatorID, credit); err != nil {
		return Found{}, err
	}

	// A region may know that something is somebody else's, which counts in all.
	uses := map[string]regionUses{}
	for again := true; again; {
		again = false
		found.work.Assets = sorted(assets)
		asked := running
		running = nil
		for _, place := range asked {
			var answer regionUses
			err := f.regions.call(ctx, *place.region, "POST", "uses", found.work, &answer)
			if err == nil && answer.Objects == nil {
				err = errors.New("its answer cannot be read")
			}
			if err != nil {
				found.Unchecked = append(found.Unchecked, place.region.Name+": "+err.Error())
				continue
			}
			running = append(running, place)
			uses[place.region.ID] = answer
			for _, id := range answer.Disputed {
				if assets[id] {
					delete(assets, id)
					found.Disputed++
					again = true
				}
			}
		}
	}
	found.Assets -= found.Disputed
	found.Disputed += claimed - found.Assets - found.Disputed

	shown := map[string]bool{}
	for _, place := range running {
		if found.maker == nil || (place.region.Ours && !found.maker.Ours) {
			found.maker = place.region
		}
		found.addRegion(place.region, place.objects, uses[place.region.ID], why, shown)
	}
	if err := f.addInventories(ctx, items, &found, why, restored, assets, shown); err != nil {
		return Found{}, err
	}
	everywhere(shown)
	if found.Uncredited, err = f.countUncredited(ctx, sorted(shown)); err != nil {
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

// addRegion lists what is in one region.
func (found *Found) addRegion(region *Region, objects []regionObject, uses regionUses,
	why func(string, time.Time, bool) Reason, shown map[string]bool) {
	at := func(position [3]int) string {
		return fmt.Sprintf("%s at %d, %d, %d", region.Name, position[0], position[1], position[2])
	}
	used := map[string]bool{}
	for _, object := range *uses.Objects {
		used[object.ObjectID] = true
		thing := Thing{OwnerID: object.OwnerID, Name: object.Name, Kind: "object", Place: at(object.Position),
			Blanked: object.blanked.String(), region: region, objectID: object.ObjectID}
		if object.Worn {
			thing.LeftFor = Worn
		}
		found.Things = append(found.Things, thing)
		for _, id := range object.Shown {
			shown[id] = true
		}
	}
	for _, object := range objects {
		created := time.Unix(object.Created, 0)
		if object.TheirParts == object.Parts {
			thing := Thing{OwnerID: object.OwnerID, Name: object.Name, Kind: "object", Place: at(object.Position),
				LeftFor: why(object.OwnerID, created, object.Worn), region: region, objectID: object.ObjectID}
			found.Things = append(found.Things, thing)
			if thing.LeftFor == "" {
				continue // and what is in it with it
			}
		} else if object.TheirParts > 0 && !used[object.ObjectID] {
			if reason := why(object.OwnerID, created, object.Worn); reason != "" {
				found.Things = append(found.Things, Thing{OwnerID: object.OwnerID, Name: object.Name, Kind: "object",
					Place: at(object.Position), LeftFor: reason,
					Blanked: fmt.Sprintf("%d of %d parts", object.TheirParts, object.Parts)})
			}
		}
		for _, item := range object.Items {
			found.Things = append(found.Things, Thing{OwnerID: object.OwnerID, Name: item.Name,
				Kind: kindOf(item.AssetType), Place: fmt.Sprintf("inside %q, %s", object.Name, at(object.Position)),
				LeftFor: why(object.OwnerID, time.Unix(item.Created, 0), object.Worn),
				region:  region, objectID: item.ObjectID, itemID: item.ItemID})
		}
	}
	for _, item := range uses.Items {
		// It names nobody, but what it is of is known to be theirs.
		thing := Thing{OwnerID: item.OwnerID, Name: item.Name, Kind: kindOf(item.AssetType),
			Place:  fmt.Sprintf("inside %q, %s", item.Inside, at(item.Position)),
			region: region, objectID: item.ObjectID, itemID: item.ItemID}
		if item.OwnerID == found.CreatorID {
			thing.LeftFor = Theirs
		} else if item.Worn {
			thing.LeftFor = Worn
		}
		found.Things = append(found.Things, thing)
	}
}

type inventoryItem struct {
	id, ownerID, creatorID, name, assetID string
	assetType                             int
	created                               time.Time
	worn                                  bool
	object                                *objectInside
}

// objectInside is what an object in the vault says of itself, and of what is in
// it at any depth.
type objectInside struct {
	parts, theirs int
	holds         bool // a part or an item of theirs, in it or in what it holds
	shows         []string
}

// readInventories lists every item that may be theirs or have something of
// theirs in it, and credits them with what their items are of.
func (f *Finder) readInventories(ctx context.Context, creatorID string,
	credit func(string, int, time.Time)) ([]inventoryItem, error) {
	rows, err := f.db.QueryContext(ctx, `
		SELECT i.id, i.owner_user_id, COALESCE(i.creator_user_id::text, ''), i.name, i.asset_type, i.asset_id,
		       i.created_at, EXISTS (SELECT 1 FROM worn_attachments w JOIN presence p ON p.user_id = w.user_id
		                             WHERE w.item_id = i.id AND w.user_id = i.owner_user_id)
		FROM inventory_items i
		WHERE i.creator_user_id = $1 OR i.creator_user_id IS NULL OR i.asset_type = $2
		ORDER BY i.owner_user_id, i.name, i.id`, creatorID, objectAsset)
	if err != nil {
		return nil, fmt.Errorf("look through inventories: %w", err)
	}
	defer rows.Close()
	var items []inventoryItem
	for rows.Next() {
		var i inventoryItem
		if err := rows.Scan(&i.id, &i.ownerID, &i.creatorID, &i.name, &i.assetType, &i.assetID,
			&i.created, &i.worn); err != nil {
			return nil, fmt.Errorf("scan inventory item: %w", err)
		}
		items = append(items, i)
	}
	if err := rows.Err(); err != nil {
		return nil, fmt.Errorf("look through inventories: %w", err)
	}
	known := map[string]*objectInside{}
	for index := range items {
		item := &items[index]
		if item.creatorID == creatorID {
			credit(item.assetID, item.assetType, item.created)
		}
		if item.assetType == objectAsset {
			if item.object, err = f.lookInside(ctx, item.assetID, creatorID, known, credit); err != nil {
				return nil, err
			}
		}
	}
	return items, nil
}

// lookInside reads an object in the vault. Nil for one that is not there, or is
// not an object of ours.
func (f *Finder) lookInside(ctx context.Context, assetID, creatorID string, known map[string]*objectInside,
	credit func(string, int, time.Time)) (*objectInside, error) {
	if inside, seen := known[assetID]; seen {
		return inside, nil
	}
	known[assetID] = nil // for one that is somehow inside itself
	var blobID string
	err := f.db.QueryRowContext(ctx, "SELECT blob_id FROM assets WHERE asset_id = $1", assetID).Scan(&blobID)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	if err != nil {
		return nil, fmt.Errorf("find object %s: %w", assetID, err)
	}
	stored, _, err := f.vault.Open(ctx, blobID)
	if errors.Is(err, vault.ErrNotFound) || errors.Is(err, vault.ErrInvalid) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	content, err := io.ReadAll(stored)
	stored.Close()
	if err != nil {
		return nil, fmt.Errorf("read object %s: %w", assetID, err)
	}
	type part struct {
		CreatorID     string `json:"creatorId"`
		FaceMaterials []struct {
			ID string `json:"id"`
		} `json:"faceMaterials"`
		Sound         string `json:"sound"`
		Particles     string `json:"particles"`
		TaskInventory []struct {
			CreatorID string `json:"creatorId"`
			AssetID   string `json:"assetId"`
			AssetType int    `json:"assetType"`
			Created   int64  `json:"creationDate"`
		} `json:"taskInventory"`
	}
	var object struct {
		part
		Format string `json:"format"`
		Parts  []part `json:"parts"`
	}
	if json.Unmarshal(content, &object) != nil {
		return nil, nil
	}
	parts := object.Parts
	if object.Format == "homeworldz-object-v1" {
		parts = []part{object.part}
	}
	if len(parts) == 0 {
		return nil, nil
	}
	inside := &objectInside{parts: len(parts)}
	for _, reference := range assetrefs.Gather(assetrefs.TypeObject, content) {
		inside.shows = append(inside.shows, reference.ID)
	}
	for _, p := range parts {
		if p.CreatorID == creatorID {
			inside.theirs++
			inside.holds = true
		}
		if p.Sound != "" {
			inside.shows = append(inside.shows, p.Sound)
		}
		// Only a region reads into these.
		if len(p.FaceMaterials) > 0 || p.Particles != "" {
			inside.shows = append(inside.shows, unread)
		}
		for _, item := range p.TaskInventory {
			if item.CreatorID == creatorID {
				inside.holds = true
				credit(item.AssetID, item.AssetType, time.Unix(item.Created, 0))
			}
			if item.AssetType != objectAsset {
				continue
			}
			nested, err := f.lookInside(ctx, item.AssetID, creatorID, known, credit)
			if err != nil {
				return nil, err
			}
			if nested != nil {
				inside.holds = inside.holds || nested.holds
				inside.shows = append(inside.shows, nested.shows...)
			}
		}
	}
	known[assetID] = inside
	return inside, nil
}

// unread stands for something shown that takes a region to read.
const unread = "?"

// creditRemoved adds what items removed before were of. Without it, taking the
// item that told whose a texture is would leave that texture standing in any
// region that was not running at the time.
func (f *Finder) creditRemoved(ctx context.Context, creatorID string, credit func(string, int, time.Time)) error {
	rows, err := f.db.QueryContext(ctx, `
		SELECT asset_id, asset_type, created_at FROM removed_content
		WHERE requested_by = $1 AND creator_user_id = $1`, creatorID)
	if err != nil {
		return fmt.Errorf("list what was removed before: %w", err)
	}
	defer rows.Close()
	for rows.Next() {
		var id string
		var assetType int
		var created time.Time
		if err := rows.Scan(&id, &assetType, &created); err != nil {
			return fmt.Errorf("scan what was removed before: %w", err)
		}
		credit(id, assetType, created)
	}
	return rows.Err()
}

// creditUploads adds what they uploaded here, of which the grid knows the maker.
func (f *Finder) creditUploads(ctx context.Context, creatorID string, credit func(string, int, time.Time)) error {
	rows, err := f.db.QueryContext(ctx,
		"SELECT asset_id, created_at FROM assets WHERE creator_user_id = $1 AND NOT is_bake", creatorID)
	if err != nil {
		return fmt.Errorf("list their uploads: %w", err)
	}
	defer rows.Close()
	for rows.Next() {
		var id string
		var created time.Time
		if err := rows.Scan(&id, &created); err != nil {
			return fmt.Errorf("scan their uploads: %w", err)
		}
		// Its type is not on record. One that is never shown does no harm.
		credit(id, assetrefs.TypeTexture, created)
	}
	return rows.Err()
}

// dropDisputed takes out what the grid has on record as somebody else's.
func (f *Finder) dropDisputed(ctx context.Context, creatorID string, assets map[string]bool) error {
	return f.eachAsset(ctx, `
		SELECT asset_id FROM assets WHERE asset_id = ANY(string_to_array($1, ',')::uuid[])
			AND creator_user_id NOT IN ($2, '00000000-0000-0000-0000-000000000000')
		UNION SELECT asset_id FROM inventory_items WHERE asset_id = ANY(string_to_array($1, ',')::uuid[])
			AND creator_user_id NOT IN ($2, '00000000-0000-0000-0000-000000000000')`,
		func(id string) { delete(assets, id) }, strings.Join(sorted(assets), ","), creatorID)
}

// countUncredited counts those that nothing says who made.
func (f *Finder) countUncredited(ctx context.Context, assets []string) (int, error) {
	credited := map[string]bool{}
	err := f.eachAsset(ctx, `
		SELECT asset_id FROM assets WHERE asset_id = ANY(string_to_array($1, ',')::uuid[])
			AND creator_user_id <> '00000000-0000-0000-0000-000000000000'
		UNION SELECT asset_id FROM inventory_items WHERE asset_id = ANY(string_to_array($1, ',')::uuid[])
			AND creator_user_id <> '00000000-0000-0000-0000-000000000000'`,
		func(id string) { credited[id] = true }, strings.Join(assets, ","))
	return len(assets) - len(credited), err
}

func (f *Finder) eachAsset(ctx context.Context, query string, do func(string), arguments ...any) error {
	rows, err := f.db.QueryContext(ctx, query, arguments...)
	if err != nil {
		return fmt.Errorf("look up who made assets: %w", err)
	}
	defer rows.Close()
	for rows.Next() {
		var id string
		if err := rows.Scan(&id); err != nil {
			return fmt.Errorf("scan who made an asset: %w", err)
		}
		do(id)
	}
	return rows.Err()
}

// addInventories lists what is in inventories.
func (f *Finder) addInventories(ctx context.Context, items []inventoryItem, found *Found,
	why func(string, time.Time, bool) Reason, restored func(time.Time) bool, assets, shown map[string]bool) error {
	const nobody = "00000000-0000-0000-0000-000000000000"
	unasked := 0
	for _, item := range items {
		thing := Thing{OwnerID: item.ownerID, Name: item.name, Kind: kindOf(item.assetType),
			Place: "inventory", itemID: item.id, assetID: item.assetID}
		theirs := item.creatorID == found.CreatorID
		if item.object == nil || item.object.theirs == item.object.parts {
			known := (item.creatorID == "" || item.creatorID == nobody) && assets[item.assetID]
			if item.object != nil && !theirs {
				known = true // all of it is theirs, whatever the item says
			}
			if !theirs && !known {
				continue
			}
			thing.LeftFor = why(item.ownerID, item.created, item.worn)
			if thing.LeftFor == Newer && !theirs && item.object == nil {
				thing.LeftFor = "" // that asset was settled as theirs already
			}
			found.Things = append(found.Things, thing)
			continue
		}
		candidate := item.object.holds
		for _, id := range item.object.shows {
			candidate = candidate || assets[id] || (id == unread && len(assets) > 0)
		}
		if !candidate || item.ownerID == found.CreatorID {
			continue
		}
		if found.maker == nil {
			unasked++
			continue
		}
		thing.prims = restored(item.created)
		answer, err := f.blankAsset(ctx, *found, thing, false)
		if err != nil {
			return fmt.Errorf("look inside %q: %w", item.name, err)
		}
		if !answer.any() {
			if item.object.holds && !thing.prims {
				thing.LeftFor = Newer
				thing.Blanked = "something in it"
				found.Things = append(found.Things, thing)
			}
			continue
		}
		thing.Blanked = answer.blanked.String()
		if item.worn {
			thing.LeftFor = Worn
		}
		for _, id := range answer.Shown {
			shown[id] = true
		}
		found.Things = append(found.Things, thing)
	}
	if unasked > 0 {
		found.Unchecked = append(found.Unchecked, fmt.Sprintf(
			"inside %d objects in inventories: that takes a running region", unasked))
	}
	return nil
}

type assetAnswer struct {
	blanked
	AssetID string   `json:"assetId"`
	Shown   []string `json:"shown"`
}

// blankAsset has a region say what of theirs is in an object in an inventory,
// or make one without it.
func (f *Finder) blankAsset(ctx context.Context, found Found, thing Thing, make bool) (assetAnswer, error) {
	which := found.work
	which.AssetID = thing.assetID
	if thing.prims {
		which.Prims = "yes"
	}
	if make {
		which.Make = "yes"
	}
	var answer assetAnswer
	err := f.regions.call(ctx, *found.maker, "POST", "asset", which, &answer)
	return answer, err
}

// shownTypes are the assets that can be part of how a build looks or sounds.
var shownTypes = map[int]bool{0: true, 1: true, 15: true, 49: true, 57: true}

// everywhere takes out what comes with every viewer or with the grid.
func everywhere(assets map[string]bool) {
	for _, id := range []string{
		"5748decc-f629-461c-9a36-a35a221fe21f", "89556747-24cb-43ed-920b-47caed15465f",
		"8dcd4a48-2d37-4909-9f78-f7a9eb4ef903", "3a367d1c-bef1-6d43-7595-e88c1e3aadb3",
		"00000000-0000-0000-0000-000000000000", unread} {
		delete(assets, id)
	}
	for _, item := range inventory.LibraryItems() {
		delete(assets, item.AssetID)
	}
}

func sorted(set map[string]bool) []string {
	list := make([]string, 0, len(set))
	for id := range set {
		list = append(list, id)
	}
	sort.Strings(list)
	return list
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
		if err := f.remove(ctx, found, thing); err != nil {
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
			"%s has asked for their work to be removed from Homeworldz. This is about to go from your region %s, "+
				"or to be made plain where it is part of something else. "+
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
			"%s has asked for their work to be removed from Homeworldz, so you no longer have these, "+
				"or they are plain now where they had something of theirs in them. "+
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
		kind := thing.Kind
		if thing.Blanked != "" {
			kind += ", without " + thing.Blanked
		}
		line := fmt.Sprintf("\n- %s (%s), %s", shorten(thing.Name), kind, shorten(thing.Place))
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

// remove takes one thing away, or their work out of it, once a copy is kept.
func (f *Finder) remove(ctx context.Context, found Found, thing Thing) error {
	creatorID := found.CreatorID
	id, err := identifier.NewUUID()
	if err != nil {
		return err
	}
	if thing.region == nil {
		assetID := ""
		if thing.Blanked != "" {
			answer, err := f.blankAsset(ctx, found, thing, true)
			if err != nil {
				return err
			}
			if answer.AssetID == thing.assetID {
				return errors.New("nothing of theirs is in it any more")
			}
			assetID = answer.AssetID
		}
		return f.removeItem(ctx, id, creatorID, assetID, thing)
	}
	which := found.work
	which.ObjectID, which.ItemID = thing.objectID, thing.itemID
	action, place := "remove", thing.Place
	if thing.Blanked != "" {
		action, place = "blank", place+", as it was"
	}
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
		id, creatorID, copied.OwnerID, copied.CreatorID, thing.region.ID, thing.objectID, place,
		copied.AssetID, copied.AssetType, copied.InventoryType, name, copied.Description, copied.Flags,
		copied.BasePermissions, copied.CurrentPermissions, copied.EveryonePermissions, copied.NextPermissions,
		copied.Created); err != nil {
		return fmt.Errorf("keep a copy: %w", err)
	}
	if err := f.regions.call(ctx, *thing.region, "POST", action, which, nil); err != nil {
		// It may have gone even so, if only the answer was lost; the copy stays
		// and is found with --kept.
		return fmt.Errorf("its copy %s is kept, but the region says: %w", id, err)
	}
	return nil
}

// removeItem takes an item out of an inventory, or with an asset has it be of
// that one instead.
func (f *Finder) removeItem(ctx context.Context, id, creatorID, assetID string, thing Thing) error {
	place := "inventory"
	if assetID != "" {
		place = "inventory, as it was"
	}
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
		SELECT $1, $2, owner_user_id, creator_user_id, folder_id, $5, asset_id, asset_type,
			inventory_type, name, description, flags, base_permissions, current_permissions,
			everyone_permissions, next_permissions, created_at
		FROM inventory_items WHERE id = $3 AND owner_user_id = $4 AND asset_id = $6 FOR UPDATE
		RETURNING folder_id`, id, creatorID, thing.itemID, thing.OwnerID, place, thing.assetID).Scan(&folder)
	if errors.Is(err, sql.ErrNoRows) {
		return errors.New("it is no longer there, or has changed")
	}
	if err != nil {
		return fmt.Errorf("keep a copy: %w", err)
	}
	query, arguments := "DELETE FROM inventory_items WHERE id = $1", []any{thing.itemID}
	if assetID != "" {
		query = `UPDATE inventory_items SET asset_id = $2, creator_user_id = NULLIF(creator_user_id, $3),
			updated_at = now() WHERE id = $1`
		arguments = append(arguments, assetID, creatorID)
	}
	if _, err := tx.ExecContext(ctx, query, arguments...); err != nil {
		return fmt.Errorf("change the item: %w", err)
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
