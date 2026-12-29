package httpapi

import (
	"context"
	"net/http"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/arrival"
	"github.com/homeworldz/server/grid/internal/estate"
	"github.com/homeworldz/server/grid/internal/inventory"
	"github.com/homeworldz/server/grid/internal/locations"
	"github.com/homeworldz/server/grid/internal/provisioning"
	"github.com/homeworldz/server/grid/internal/regions"
	"github.com/homeworldz/server/grid/internal/transit"
)

// Someone an estate bans is let into none of its regions, however they come.
func TestAnEstateKeepsOutWhomItBans(t *testing.T) {
	const open = "11111111-1111-4111-8111-111111111111"
	const closed = "22222222-2222-4222-8222-222222222222"
	const openOwner = "33333333-3333-4333-8333-333333333333"
	const closedOwner = "44444444-4444-4444-8444-444444444444"
	ctx := context.Background()
	identities := newMemoryIdentityStore()
	user, err := identities.CreateUser(ctx, "banned.user", "development-password")
	if err != nil {
		t.Fatal(err)
	}
	regionStore := newMemoryRegionStore()
	for _, item := range []struct {
		id, name, host string
		x              int
	}{{open, "Welcome", "127.0.0.11", 1000}, {closed, "Sandbox", "127.0.0.12", 1001}} {
		if _, err := regionStore.RegisterProvisioned(ctx, item.id, regions.Registration{
			Name: item.name, GridX: item.x, GridY: 1000, PublicEndpoint: "http://" + item.host + ":42001",
			ViewerPort: 42002, LeaseDuration: time.Minute}); err != nil {
			t.Fatal(err)
		}
	}
	path := filepath.Join(t.TempDir(), "regions.json")
	if err := os.WriteFile(path, []byte(`[
{"id":"`+open+`","name":"Welcome","ownerUserId":"`+openOwner+`","mapX":1000,"mapY":1000,"accessKey":"welcome-key"},
{"id":"`+closed+`","name":"Sandbox","ownerUserId":"`+closedOwner+`","mapX":1001,"mapY":1000,"accessKey":"sandbox-key"}
]`), 0600); err != nil {
		t.Fatal(err)
	}
	provisioned, err := provisioning.Load(path)
	if err != nil {
		t.Fatal(err)
	}
	estates := estate.NewMemoryStore()
	handler := New(checker{}, "test", Options{ServiceToken: "secret", Identity: identities, Regions: regionStore,
		Provisioned: provisioned, Estates: estates, Transits: newMemoryTransitStore(identities.now),
		Inventory: &memoryInventoryStore{folders: make(map[string][]inventory.Folder)},
		Locations: memoryLocationStore{value: locations.Location{UserID: user.ID, RegionID: closed}},
		Welcome:   []arrival.Point{{Region: "Welcome", X: 127, Y: 127, Z: 23}}})
	login := func(start string) (string, string) {
		t.Helper()
		fields := viewerResponse(t, handler, viewerRequest("Banned", "User", "development-password", start))
		return fields["login"].text(), fields["sim_ip"].text()
	}
	cross := func(id string, want int) {
		t.Helper()
		session, err := identities.CreateSession(ctx, "banned.user", "development-password", time.Minute)
		if err != nil {
			t.Fatal(err)
		}
		if err := identities.AssignViewerDestination(ctx, session.ID, 1234, open); err != nil {
			t.Fatal(err)
		}
		requestRegion[transit.Transit](t, handler, http.MethodPost, "/api/v1/transits", `{"id":"`+id+
			`","agentId":"`+user.ID+`","sessionId":"`+session.ID+`","sourceRegionId":"`+open+
			`","destinationRegionId":"`+closed+
			`","position":{"x":10,"y":10,"z":30},"lookAt":{"x":1,"y":0,"z":0}}`, want)
	}

	if ok, where := login("last"); ok != "true" || where != "127.0.0.12" {
		t.Fatalf("before the ban, login %q went to %q", ok, where)
	}
	est, err := estates.ForRegion(ctx, closed, closedOwner)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := estates.SetMember(ctx, est.ID, user.ID, estate.RoleBannedUser, true); err != nil {
		t.Fatal(err)
	}
	if ok, where := login("last"); ok != "true" || where != "127.0.0.11" {
		t.Fatalf("banned from their last region, login %q went to %q", ok, where)
	}
	if ok, _ := login("uri:Sandbox&10&10&30"); ok != "false" {
		t.Fatal("a banned user logged in to the region by name")
	}
	cross("55555555-5555-4555-8555-555555555555", http.StatusForbidden)
	if _, err := estates.SetMember(ctx, est.ID, user.ID, estate.RoleBannedUser, false); err != nil {
		t.Fatal(err)
	}
	cross("66666666-6666-4666-8666-666666666666", http.StatusOK)
}

func TestSeenOnlineAcrossTheGrid(t *testing.T) {
	const asker, friend, stranger = "20000000-0000-4000-8000-000000000001", "20000000-0000-4000-8000-000000000002", "20000000-0000-4000-8000-000000000003"
	const away = "20000000-0000-4000-8000-000000000004"
	presences := newMemoryPresenceStore()
	presences.now = time.Now()
	for _, id := range []string{friend, stranger} {
		if _, err := presences.Update(context.Background(), id, "30000000-0000-4000-8000-000000000001"); err != nil {
			t.Fatal(err)
		}
	}
	list := newMemoryFriendStore()
	handler := New(checker{}, "test", Options{ServiceToken: "secret", Presence: presences, Friends: list})
	online := func(who string) bool {
		t.Helper()
		return requestRegion[struct {
			Online bool `json:"online"`
		}](t, handler, http.MethodGet, "/api/v1/friends/"+asker+"/"+who+"/online", "", http.StatusOK).Online
	}
	list.rights[[2]string{asker, friend}], list.rights[[2]string{friend, asker}] = 1, 1
	if !online(friend) || !online(stranger) || online(away) {
		t.Fatalf("friend %v, stranger %v, away %v", online(friend), online(stranger), online(away))
	}
	list.rights[[2]string{friend, asker}] = 0
	list.rights[[2]string{asker, friend}] = 0
	if online(friend) {
		t.Fatal("a friend who hides is seen online")
	}
}
