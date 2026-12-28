package httpapi

import (
	"context"
	"encoding/json"
	"io"
	"net/http"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/friends"
	"github.com/homeworldz/server/grid/internal/presence"
	"github.com/homeworldz/server/grid/internal/regions"
)

type memoryFriendStore struct {
	rights map[[2]string]int
	offers map[[2]string]bool // whether shown
}

func newMemoryFriendStore() *memoryFriendStore {
	return &memoryFriendStore{rights: map[[2]string]int{}, offers: map[[2]string]bool{}}
}

func (s *memoryFriendStore) List(_ context.Context, userID string) ([]friends.Friend, error) {
	list := make([]friends.Friend, 0)
	for pair, given := range s.rights {
		if pair[0] == userID {
			list = append(list, friends.Friend{UserID: pair[1], RightsGiven: given,
				RightsHeld: s.rights[[2]string{pair[1], userID}]})
		}
	}
	return list, nil
}

func (s *memoryFriendStore) Offer(_ context.Context, from, to, _ string) error {
	if _, ok := s.rights[[2]string{from, to}]; ok {
		return friends.ErrAlreadyFriends
	}
	s.offers[[2]string{from, to}] = false
	return nil
}

func (s *memoryFriendStore) Offers(_ context.Context, to string, all bool) ([]friends.Offer, error) {
	list := make([]friends.Offer, 0)
	for pair, shown := range s.offers {
		if pair[1] == to && (all || !shown) {
			list = append(list, friends.Offer{FromUserID: pair[0], Message: "be my friend", OfferedAt: time.Unix(1000, 0)})
		}
	}
	return list, nil
}

func (s *memoryFriendStore) MarkShown(_ context.Context, from, to string) error {
	s.offers[[2]string{from, to}] = true
	return nil
}

func (s *memoryFriendStore) Accept(_ context.Context, user, from string) error {
	if _, ok := s.offers[[2]string{from, user}]; !ok {
		return friends.ErrNoOffer
	}
	delete(s.offers, [2]string{from, user})
	s.rights[[2]string{from, user}], s.rights[[2]string{user, from}] = 1, 1
	return nil
}

func (s *memoryFriendStore) Decline(_ context.Context, user, from string) error {
	if _, ok := s.offers[[2]string{from, user}]; !ok {
		return friends.ErrNoOffer
	}
	delete(s.offers, [2]string{from, user})
	return nil
}

func (s *memoryFriendStore) Remove(_ context.Context, user, friend string) error {
	if _, ok := s.rights[[2]string{user, friend}]; !ok {
		return friends.ErrNotFriends
	}
	delete(s.rights, [2]string{user, friend})
	delete(s.rights, [2]string{friend, user})
	return nil
}

func (s *memoryFriendStore) SetRights(_ context.Context, user, friend string, asked int) (int, int, error) {
	if _, ok := s.rights[[2]string{user, friend}]; !ok {
		return 0, 0, friends.ErrNotFriends
	}
	before := s.rights[[2]string{user, friend}]
	after := friends.SettleRights(before, asked)
	s.rights[[2]string{user, friend}] = after
	return before, after, nil
}

// A region that takes everything and says what it was given.
type listeningRegion struct{ heard chan string }

func (t *listeningRegion) RoundTrip(request *http.Request) (*http.Response, error) {
	if request.Method == http.MethodGet && strings.Contains(request.URL.Path, "/agent-locations/") &&
		request.Header.Get("Authorization") == "Bearer secret" {
		return &http.Response{StatusCode: http.StatusOK, Request: request,
			Body: io.NopCloser(strings.NewReader(`{"x":230528.5,"y":230410.25}`))}, nil
	}
	body, _ := io.ReadAll(request.Body)
	var said struct {
		ToUserID, FriendID, FromUserID, Kind string
		Dialog, Rights                       int
	}
	_ = json.Unmarshal(body, &said)
	text := said.Kind + " " + said.FriendID + ">" + said.ToUserID
	if strings.HasSuffix(request.URL.Path, "/instant-messages") {
		text = map[int]string{38: "offer ", 39: "accepted "}[said.Dialog] + said.FromUserID + ">" + said.ToUserID
	}
	t.heard <- text
	return &http.Response{StatusCode: http.StatusNoContent, Body: http.NoBody, Request: request}, nil
}

func TestFriendshipIsOfferedAcceptedSeenAndEnded(t *testing.T) {
	const regionID = "30000000-0000-4000-8000-000000000001"
	ctx := context.Background()
	identities := newMemoryIdentityStore()
	jim, err := identities.CreateUser(ctx, "jim.friend", "development-password")
	if err != nil {
		t.Fatal(err)
	}
	spicy, err := identities.CreateUser(ctx, "spicy.friend", "development-password")
	if err != nil {
		t.Fatal(err)
	}
	presences := newMemoryPresenceStore()
	presences.now = time.Now()
	regionStore := newMemoryRegionStore()
	if _, err := regionStore.RegisterProvisioned(ctx, regionID, regions.Registration{
		Name: "Welcome", GridX: 1000, GridY: 1000, LeaseDuration: time.Hour,
		PublicEndpoint: "http://region.invalid:42011", ViewerPort: 42012}); err != nil {
		t.Fatal(err)
	}
	for id, region := range regionStore.regions {
		region.LeaseExpiresAt = time.Now().Add(time.Hour)
		regionStore.regions[id] = region
	}
	region := &listeningRegion{heard: make(chan string, 16)}
	handler := New(checker{}, "test", Options{Identity: identities, Presence: presences, Regions: regionStore,
		Messages: &memoryMessageStore{}, Friends: newMemoryFriendStore(), ServiceToken: "secret",
		OutfitHTTPClient: &http.Client{Transport: region}})
	// What the regions are told, in any order, and nothing besides.
	hears := func(want ...string) {
		t.Helper()
		got := make([]string, 0)
		for range want {
			select {
			case text := <-region.heard:
				got = append(got, text)
			case <-time.After(2 * time.Second):
				t.Fatalf("regions heard %v, want %v", got, want)
			}
		}
		select {
		case text := <-region.heard:
			t.Fatalf("regions heard %q besides %v", text, want)
		case <-time.After(30 * time.Millisecond):
		}
		slices.Sort(got)
		slices.Sort(want)
		if !slices.Equal(got, want) {
			t.Fatalf("regions heard %v, want %v", got, want)
		}
	}
	act := func(user, friend, action, body string, status int) {
		t.Helper()
		requestRegion[friendRightsResult](t, handler, http.MethodPost,
			"/api/v1/friends/"+user+"/"+friend+"/"+action, body, status)
	}
	arrive := func(user string) {
		t.Helper()
		requestRegion[presence.Presence](t, handler, http.MethodPut, "/api/v1/presence/"+user,
			`{"regionId":"`+regionID+`"}`, http.StatusOK)
	}
	leave := func(user string) {
		t.Helper()
		requestRegion[struct{}](t, handler, http.MethodDelete, "/api/v1/presence/"+user, "", http.StatusNoContent)
	}
	retrieve := func(user, query string) retrievedInstantMessages {
		t.Helper()
		return requestRegion[retrievedInstantMessages](t, handler, http.MethodPost,
			"/api/v1/instant-messages/"+user+"/retrieve"+query, "", http.StatusOK)
	}
	offer := `{"fromUserId":"` + jim.ID + `","fromName":"Jim Friend","toUserId":"` + spicy.ID +
		`","dialog":38,"message":"be my friend"}`

	act(spicy.ID, jim.ID, "accept", `{}`, http.StatusNotFound)

	// Offered while she is away, it is there when she logs in, and still at
	// the next login if she has not answered.
	arrive(jim.ID)
	if got := requestRegion[instantMessageResult](t, handler, http.MethodPost, "/api/v1/instant-messages", offer,
		http.StatusOK); got.Delivered || !got.Stored || got.Online {
		t.Fatalf("offer to someone away = %+v", got)
	}
	arrive(spicy.ID)
	if got := retrieve(spicy.ID, "?login=1"); len(got.Offers) != 1 || got.Offers[0].FromUserID != jim.ID ||
		got.Offers[0].FromName != jim.Username || len(got.OnlineFriends) != 0 {
		t.Fatalf("at login = %+v", got)
	}
	if got := retrieve(spicy.ID, ""); len(got.Offers) != 0 {
		t.Fatalf("an offer already shown came again: %+v", got)
	}
	if got := retrieve(spicy.ID, "?login=1"); len(got.Offers) != 1 {
		t.Fatalf("an unanswered offer was forgotten: %+v", got)
	}
	hears()

	act(spicy.ID, jim.ID, "accept", `{"name":"Spicy Friend"}`, http.StatusNoContent)
	hears("accepted "+spicy.ID+">"+jim.ID, "online "+spicy.ID+">"+jim.ID, "online "+jim.ID+">"+spicy.ID)
	requestRegion[Error](t, handler, http.MethodPost, "/api/v1/instant-messages", offer, http.StatusConflict)

	// Coming and going is told once, not at every heartbeat.
	leave(spicy.ID)
	hears("offline " + spicy.ID + ">" + jim.ID)
	arrive(spicy.ID)
	arrive(spicy.ID)
	hears("online " + spicy.ID + ">" + jim.ID)
	if got := retrieve(spicy.ID, "?login=1"); len(got.OnlineFriends) != 1 || got.OnlineFriends[0].UserID != jim.ID {
		t.Fatalf("friends online at login = %+v", got)
	}

	// Jim hides from her: she sees him go, and is not told when he returns.
	act(jim.ID, spicy.ID, "rights", `{"rights":0}`, http.StatusOK)
	hears("rights "+jim.ID+">"+spicy.ID, "offline "+jim.ID+">"+spicy.ID)
	hiding := func(user string) []onlineFriend {
		t.Helper()
		return requestRegion[hidingFriends](t, handler, http.MethodGet, "/api/v1/friends/"+user+"/hiding", "",
			http.StatusOK).Friends
	}
	if got := hiding(spicy.ID); len(got) != 1 || got[0].UserID != jim.ID {
		t.Fatalf("hiding from her = %+v", got)
	}
	if got := hiding(jim.ID); len(got) != 0 {
		t.Fatalf("hiding from him = %+v", got)
	}
	leave(jim.ID)
	message := func(from, to string) instantMessageResult {
		t.Helper()
		return requestRegion[instantMessageResult](t, handler, http.MethodPost, "/api/v1/instant-messages",
			`{"fromUserId":"`+from+`","fromName":"A Friend","toUserId":"`+to+`","dialog":0,"message":"there?"}`, http.StatusOK)
	}
	if got := message(spicy.ID, jim.ID); !got.Stored || !got.StatusHidden {
		t.Fatalf("message to a hidden friend = %+v", got)
	}
	arrive(jim.ID)
	hears()
	if got := retrieve(spicy.ID, "?login=1"); len(got.OnlineFriends) != 0 {
		t.Fatalf("a hidden friend was listed: %+v", got)
	}
	place := "/api/v1/friends/" + spicy.ID + "/" + jim.ID + "/location"
	requestRegion[Error](t, handler, http.MethodGet, place, "", http.StatusNotFound)
	// The map brings being seen online with it.
	act(jim.ID, spicy.ID, "rights", `{"rights":2}`, http.StatusOK)
	hears("rights "+jim.ID+">"+spicy.ID, "online "+jim.ID+">"+spicy.ID)
	if got := requestRegion[friendPlace](t, handler, http.MethodGet, place, "", http.StatusOK); got != (friendPlace{X: 230528.5, Y: 230410.25}) {
		t.Fatalf("on the map at %+v", got)
	}
	// It was one way only.
	requestRegion[Error](t, handler, http.MethodGet, "/api/v1/friends/"+jim.ID+"/"+spicy.ID+"/location", "", http.StatusNotFound)
	// Without the map again, he did not just come online.
	act(jim.ID, spicy.ID, "rights", `{"rights":1}`, http.StatusOK)
	hears("rights " + jim.ID + ">" + spicy.ID)
	requestRegion[Error](t, handler, http.MethodGet, place, "", http.StatusNotFound)
	// A right that is not kept changes nothing, and nobody is told.
	act(jim.ID, spicy.ID, "rights", `{"rights":5}`, http.StatusOK)
	hears()
	act(jim.ID, spicy.ID, "rights", `{"rights":3}`, http.StatusOK)
	hears("rights " + jim.ID + ">" + spicy.ID)
	leave(jim.ID)
	hears("offline " + jim.ID + ">" + spicy.ID)
	requestRegion[Error](t, handler, http.MethodGet, place, "", http.StatusNotFound)
	if got := message(spicy.ID, jim.ID); !got.Stored || got.StatusHidden {
		t.Fatalf("message to a friend who is away = %+v", got)
	}
	arrive(jim.ID)
	hears("online " + jim.ID + ">" + spicy.ID)

	act(spicy.ID, jim.ID, "remove", `{}`, http.StatusNoContent)
	hears("removed " + spicy.ID + ">" + jim.ID)
	act(spicy.ID, jim.ID, "remove", `{}`, http.StatusNotFound)

	// With her there it is shown at once, and declining tells nobody.
	if got := requestRegion[instantMessageResult](t, handler, http.MethodPost, "/api/v1/instant-messages", offer,
		http.StatusOK); !got.Delivered || !got.Stored {
		t.Fatalf("offer to someone here = %+v", got)
	}
	hears("offer " + jim.ID + ">" + spicy.ID)
	act(spicy.ID, jim.ID, "decline", `{}`, http.StatusNoContent)
	hears()
	if got := retrieve(spicy.ID, "?login=1"); len(got.Offers) != 0 {
		t.Fatalf("a declined offer came back: %+v", got)
	}
}

func TestFriendsAreToldOfSomeoneWhoseHeartbeatStops(t *testing.T) {
	const regionID = "30000000-0000-4000-8000-000000000001"
	const gone, watcher = "20000000-0000-4000-8000-000000000001", "20000000-0000-4000-8000-000000000002"
	ctx := context.Background()
	regionStore := newMemoryRegionStore()
	if _, err := regionStore.RegisterProvisioned(ctx, regionID, regions.Registration{
		Name: "Welcome", GridX: 1000, GridY: 1000, LeaseDuration: time.Hour,
		PublicEndpoint: "http://region.invalid:42011", ViewerPort: 42012}); err != nil {
		t.Fatal(err)
	}
	for id, region := range regionStore.regions {
		region.LeaseExpiresAt = time.Now().Add(time.Hour)
		regionStore.regions[id] = region
	}
	presences := newMemoryPresenceStore()
	presences.now = time.Now()
	_, _ = presences.Update(ctx, watcher, regionID)
	list := newMemoryFriendStore()
	list.rights[[2]string{gone, watcher}], list.rights[[2]string{watcher, gone}] = 1, 1
	region := &listeningRegion{heard: make(chan string, 4)}
	api := &API{presence: presences, regions: regionStore, friends: list, serviceToken: "secret",
		outfitHTTP: &http.Client{Transport: region}}

	// A later heartbeat puts it off, and a logout calls it off.
	api.expectHeartbeat(gone, 20*time.Millisecond)
	api.expectHeartbeat(gone, time.Hour)
	api.expectHeartbeat(watcher, 20*time.Millisecond)
	api.stopExpecting(watcher)
	select {
	case text := <-region.heard:
		t.Fatalf("told %q while a heartbeat was still expected", text)
	case <-time.After(100 * time.Millisecond):
	}
	api.expectHeartbeat(gone, 10*time.Millisecond)
	select {
	case text := <-region.heard:
		if text != "offline "+gone+">"+watcher {
			t.Fatalf("told %q", text)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("friends were not told")
	}
}

func TestLoginCarriesTheFriendsList(t *testing.T) {
	fields := &loginFields{friends: []friends.Friend{{UserID: "20000000-0000-4000-8000-000000000001", RightsGiven: 0, RightsHeld: 1}}}
	api := &API{}
	encoded, err := json.Marshal(api.xmlrpcLoginResponse(fields))
	if err != nil {
		t.Fatal(err)
	}
	if text := string(encoded); !strings.Contains(text, "buddy_rights_has") || !strings.Contains(text, "20000000-0000-4000-8000-000000000001") {
		t.Fatalf("XML-RPC friends list = %s", text)
	}
	if text := api.llsdLoginResponse(fields); !strings.Contains(text,
		"<key>buddy_rights_given</key><integer>0</integer><key>buddy_rights_has</key><integer>1</integer>") {
		t.Fatalf("LLSD friends list missing from %s", text)
	}
}
