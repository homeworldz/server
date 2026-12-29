package httpapi

import (
	"context"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/objectnames"
	"github.com/homeworldz/server/grid/internal/provisioning"
	"github.com/homeworldz/server/grid/internal/regions"
)

// The region's tests check this same signature.
func TestObjectDeliverySignature(t *testing.T) {
	key := sha256.Sum256([]byte("region-key"))
	got := signObjectDelivery(key[:], "11111111-1111-4111-8111-111111111111", "1800000000", []byte(`{"kind":"lost"}`))
	if got != "44bff95879f5154271bb3a40ae2fd3ce3dcd74be9c36e3f75233bc925a3a31d8" {
		t.Fatalf("signature = %s", got)
	}
}

type fakeNames struct {
	objectnames.Store
	mu        sync.Mutex
	confirmed bool
	holder    objectnames.Holder
	missing   bool
	outcome   objectnames.Outcome
	lost      string
	regionID  string
	moved     []string
	near      map[string]objectnames.Holder // by region
	looked    []string
}

func (f *fakeNames) Confirmed(context.Context, string, string, string) (bool, error) {
	return f.confirmed, nil
}

func (f *fakeNames) Register(_ context.Context, regionID string, _ objectnames.Name) (objectnames.Outcome, string, error) {
	f.regionID = regionID
	return f.outcome, f.lost, nil
}

func (f *fakeNames) Move(_ context.Context, from, to string, objects []string) error {
	f.moved = append([]string{from, to}, objects...)
	return nil
}

func (f *fakeNames) Find(context.Context, string, string) (objectnames.Holder, error) {
	f.mu.Lock()
	defer f.mu.Unlock()
	if f.missing {
		return objectnames.Holder{}, objectnames.ErrNotFound
	}
	return f.holder, nil
}

func (f *fakeNames) FindNearby(_ context.Context, _, _ string, regionIDs []string) ([]objectnames.Holder, error) {
	f.mu.Lock()
	defer f.mu.Unlock()
	f.looked = regionIDs
	var holders []objectnames.Holder
	for _, id := range regionIDs {
		if holder, ok := f.near[id]; ok {
			holder.RegionID = id
			holders = append(holders, holder)
		}
	}
	return holders, nil
}

func (f *fakeNames) place(regionID string) {
	f.mu.Lock()
	defer f.mu.Unlock()
	f.holder.RegionID = regionID
}

// Two regions that answer deliveries as told, checking each is signed for the
// region it went to.
type fakeRegions struct {
	t       *testing.T
	keys    map[string]string
	answers map[string]func(objectDelivery) (string, error)
	got     chan objectDelivery
}

func (f *fakeRegions) RoundTrip(request *http.Request) (*http.Response, error) {
	body, _ := io.ReadAll(request.Body)
	host := request.URL.Hostname()
	key := sha256.Sum256([]byte(f.keys[host]))
	header := request.Header
	if request.URL.Path != "/base/api/v1/object-deliveries" ||
		header.Get("X-Homeworldz-Delivery-Signature") != signObjectDelivery(key[:],
			header.Get("X-Homeworldz-Delivery-Id"), header.Get("X-Homeworldz-Delivery-Time"), body) {
		f.t.Errorf("delivery to %s%s is not signed for it", host, request.URL.Path)
	}
	if header.Get("Authorization") != "" {
		f.t.Error("a delivery carried a credential")
	}
	var delivery objectDelivery
	if err := json.Unmarshal(body, &delivery); err != nil {
		f.t.Error(err)
	}
	f.got <- delivery
	answer, err := f.answers[host](delivery)
	if err != nil {
		return nil, err
	}
	return &http.Response{StatusCode: http.StatusOK, Body: io.NopCloser(strings.NewReader(answer)), Request: request}, nil
}

const (
	hereID   = "30000000-0000-4000-8000-000000000001"
	thereID  = "30000000-0000-4000-8000-000000000002"
	northID  = "30000000-0000-4000-8000-000000000004"
	cornerID = "30000000-0000-4000-8000-000000000005"
	ownerID  = "40000000-0000-4000-8000-000000000001"
	objectID = "50000000-0000-4000-8000-000000000001"
	scriptID = "60000000-0000-4000-8000-000000000001"
)

type messageRig struct {
	t       *testing.T
	names   *fakeNames
	regions *fakeRegions
	handler http.Handler
}

func newMessageRig(t *testing.T) *messageRig {
	leases := newMemoryRegionStore()
	path := filepath.Join(t.TempDir(), "regions.json")
	if err := os.WriteFile(path, []byte(`[
  {"id":"`+hereID+`","name":"Here","mapX":1000,"mapY":1000,"publicEndpoint":"http://here.invalid","viewerPort":42012,"accessKey":"here-key"},
  {"id":"`+thereID+`","name":"There","mapX":1001,"mapY":1000,"publicEndpoint":"http://there.invalid","viewerPort":42012,"accessKey":"there-key"},
  {"id":"`+northID+`","name":"North","mapX":1000,"mapY":1001,"publicEndpoint":"http://north.invalid","viewerPort":42012,"accessKey":"north-key"},
  {"id":"`+cornerID+`","name":"Corner","mapX":1001,"mapY":1001,"publicEndpoint":"http://corner.invalid","viewerPort":42012,"accessKey":"corner-key"}
]`), 0o600); err != nil {
		t.Fatal(err)
	}
	registry, err := provisioning.Load(path)
	if err != nil {
		t.Fatal(err)
	}
	for index, id := range []string{hereID, thereID, northID, cornerID} {
		host := []string{"here", "there", "north", "corner"}[index]
		if _, err := leases.RegisterProvisioned(context.Background(), id, regions.Registration{
			Name: host, GridX: 1000 + index%2, GridY: 1000 + index/2, LeaseDuration: time.Hour,
			PublicEndpoint: "http://" + host + ".invalid:42011/base", ViewerPort: 42012}); err != nil {
			t.Fatal(err)
		}
	}
	took := func(objectDelivery) (string, error) { return `{"result":0,"held":true}`, nil }
	fake := &fakeRegions{t: t, got: make(chan objectDelivery, 16),
		keys:    map[string]string{"here.invalid": "here-key", "there.invalid": "there-key", "north.invalid": "north-key"},
		answers: map[string]func(objectDelivery) (string, error){"here.invalid": took, "there.invalid": took, "north.invalid": took}}
	names := &fakeNames{holder: objectnames.Holder{RegionID: thereID, ObjectID: objectID}}
	return &messageRig{t, names, fake, New(checker{}, "test", Options{Regions: leases,
		Provisioned: registry, ServiceToken: "secret", ObjectNames: names,
		OutfitHTTPClient: &http.Client{Transport: fake}})}
}

func (m *messageRig) post(regionID, key, path, body string) *httptest.ResponseRecorder {
	request := httptest.NewRequest(http.MethodPost, "/api/v1/region-runtime/"+regionID+"/"+path, strings.NewReader(body))
	request.Header.Set("Authorization", "Bearer "+key)
	response := httptest.NewRecorder()
	m.handler.ServeHTTP(response, request)
	return response
}

func (m *messageRig) want(path, body, answer string) {
	m.t.Helper()
	response := m.post(hereID, "here-key", path, body)
	if got := strings.TrimSpace(response.Body.String()); response.Code != http.StatusOK || got != answer {
		m.t.Fatalf("%s = %d %s, want %s", path, response.Code, got, answer)
	}
}

var (
	senderFields = fmt.Sprintf(`"objectId":"%s","scriptId":"%s","ownerId":"%s"`, objectID, scriptID, ownerID)
	byName       = fmt.Sprintf(`{%s,"toOwnerId":"%s","toName":"Door","message":"a\"b"}`, senderFields, ownerID)
	byObject     = fmt.Sprintf(`{%s,"toRegionId":"%s","toObjectId":"%s","toScriptId":"%s","message":"hi"}`,
		senderFields, thereID, objectID, scriptID)
)

func TestObjectMessageSaysWhoseOnlyWhenConfirmed(t *testing.T) {
	m := newMessageRig(t)
	m.want("object-messages", byName, `{"result":0}`)
	got := <-m.regions.got
	if got.OwnerID != "" || got.RegionID != hereID || got.ObjectID != objectID || got.ScriptID != scriptID ||
		string(got.ToName) != "Door" || string(got.MessageBytes) != `a"b` {
		t.Fatalf("delivered %+v", got)
	}
	m.names.confirmed = true
	m.want("object-messages", byName, `{"result":0}`)
	if got := <-m.regions.got; got.OwnerID != ownerID {
		t.Fatalf("a confirmed owner was not passed on: %+v", got)
	}
	m.want("object-messages", byObject, `{"result":0}`)
	if got := <-m.regions.got; got.ToObjectID != objectID || got.ToScriptID != scriptID || len(got.ToName) != 0 {
		t.Fatalf("delivered %+v", got)
	}
}

func TestObjectMessageOutcomes(t *testing.T) {
	m := newMessageRig(t)
	reply := func(answer string, err error) {
		m.regions.answers["there.invalid"] = func(objectDelivery) (string, error) { return answer, err }
	}
	reply(`{"result":-2,"held":true}`, nil)
	m.want("object-messages", byName, `{"result":-2}`)
	// Held but not taken is final: nothing is sent twice.
	reply(`{"result":-1,"held":true}`, nil)
	m.want("object-messages", byName, `{"result":-1}`)
	reply(`{"result":-1,"held":false}`, nil)
	m.want("object-messages", byObject, `{"result":-1}`)
	reply("", &net.OpError{Op: "dial", Err: errors.New("refused")})
	m.want("object-messages", byName, `{"result":-6}`)
	reply("", errors.New("cut off"))
	m.want("object-messages", byName, `{"result":-7}`)
	reply(`nonsense`, nil)
	m.want("object-messages", byName, `{"result":-7}`)
	if len(m.regions.got) != 6 {
		t.Fatalf("%d deliveries, want 6", len(m.regions.got))
	}
	m.names.place("30000000-0000-4000-8000-000000000003")
	m.want("object-messages", byName, `{"result":-6}`)
	m.names.missing = true
	m.want("object-messages", byName, `{"result":-1}`)
	m.want("object-messages", strings.Replace(byName, `a\"b`, strings.Repeat("x", 1025), 1), `{"result":-3}`)
}

// A name whose object is on its way is followed to where it goes.
func TestObjectMessageFollowsACrossing(t *testing.T) {
	m := newMessageRig(t)
	m.regions.answers["there.invalid"] = func(objectDelivery) (string, error) {
		time.AfterFunc(300*time.Millisecond, func() { m.names.place(hereID) })
		return `{"result":-1,"held":false}`, nil
	}
	m.want("object-messages", byName, `{"result":0}`)
	if len(m.regions.got) != 2 {
		t.Fatalf("%d deliveries, want 2", len(m.regions.got))
	}
}

// A nearby name reaches its holder in every region sharing an edge.
func TestObjectMessageReachesEveryNearbyHolder(t *testing.T) {
	m := newMessageRig(t)
	near := strings.Replace(byName, `"toName":"Door"`, `"toName":"Door","scope":1`, 1)
	reply := func(host string, answers ...string) {
		m.regions.answers[host+".invalid"] = func(objectDelivery) (string, error) {
			answer := answers[0]
			if len(answers) > 1 {
				answers = answers[1:]
			}
			return answer, nil
		}
	}
	delivered := func(want int) {
		t.Helper()
		if len(m.regions.got) != want {
			t.Fatalf("%d deliveries, want %d", len(m.regions.got), want)
		}
		for ; want > 0; want-- {
			if got := <-m.regions.got; got.ToScope != objectnames.ScopeNearby {
				t.Fatalf("delivered %+v", got)
			}
		}
	}
	m.want("object-messages", near, `{"result":-1}`)
	if fmt.Sprint(m.names.looked) != fmt.Sprint([]string{hereID, thereID, northID}) {
		t.Fatalf("looked in %v", m.names.looked)
	}
	one := objectnames.Holder{ObjectID: "one"}
	two := objectnames.Holder{ObjectID: "two"}
	m.names.near = map[string]objectnames.Holder{thereID: one, northID: two}
	m.want("object-messages", near, `{"result":0}`)
	delivered(2)
	// One that took it is success; short of that, a full queue says more
	// than there being nobody.
	reply("there", `{"result":-1,"held":true}`)
	m.want("object-messages", near, `{"result":0}`)
	delivered(2)
	reply("north", `{"result":-2,"held":true}`)
	m.want("object-messages", near, `{"result":-2}`)
	delivered(2)

	// One on its way is followed, and the other is not sent it again.
	reply("north", `{"result":0,"held":true}`)
	m.regions.answers["there.invalid"] = func(objectDelivery) (string, error) {
		time.AfterFunc(300*time.Millisecond, func() {
			m.names.mu.Lock()
			defer m.names.mu.Unlock()
			m.names.near = map[string]objectnames.Holder{hereID: one, northID: two}
		})
		return `{"result":-1,"held":false}`, nil
	}
	m.want("object-messages", near, `{"result":0}`)
	delivered(3)
	// Nor is one that crossed after it took it.
	reply("there", `{"result":0,"held":true}`)
	m.names.near = map[string]objectnames.Holder{thereID: one, northID: two}
	m.regions.answers["north.invalid"] = func(objectDelivery) (string, error) {
		m.names.mu.Lock()
		defer m.names.mu.Unlock()
		m.names.near = map[string]objectnames.Holder{thereID: one, hereID: two}
		return `{"result":0,"held":true}`, nil
	}
	m.want("object-messages", near, `{"result":0}`)
	delivered(2)

	m.names.near = map[string]objectnames.Holder{thereID: {ObjectID: objectID, OwnerOnly: true}, northID: two}
	m.want("object-names/find", fmt.Sprintf(`{"ownerId":"%s","name":"Door","objectId":"%s","objectOwnerId":"%s","scope":1}`,
		ownerID, scriptID, hereID), `{"objectId":"two"}`)
	m.want("object-messages", strings.Replace(near, `"scope":1`, `"scope":2`, 1), `{"result":-3}`)
}

func TestObjectNameRoutes(t *testing.T) {
	m := newMessageRig(t)
	named := fmt.Sprintf(`{"ownerId":"%s","name":"Door","objectId":"%s","scriptId":"%s"}`, ownerID, objectID, scriptID)
	// The region is the one the key is for.
	if response := m.post(thereID, "here-key", "object-names/register", named); response.Code != http.StatusUnauthorized {
		t.Fatalf("another region's key = %d", response.Code)
	}
	for outcome, result := range map[objectnames.Outcome]int{objectnames.Registered: 0, objectnames.InUse: -5,
		objectnames.LimitReached: -4, objectnames.UnknownOwner: -3} {
		m.names.outcome = outcome
		m.want("object-names/register", named, fmt.Sprintf(`{"result":%d}`, result))
	}
	if m.names.regionID != hereID {
		t.Fatalf("registered in %s", m.names.regionID)
	}
	m.want("object-names/register", strings.Replace(named, "Door", strings.Repeat("x", 64), 1), `{"result":-3}`)
	// The region it was taken from is told.
	m.names.outcome, m.names.lost = objectnames.Registered, thereID
	m.want("object-names/register", named, `{"result":0}`)
	select {
	case got := <-m.regions.got:
		if got.Kind != "lost" || string(got.ToName) != "Door" || got.ToOwnerID != ownerID {
			t.Fatalf("told %+v", got)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("the region that lost the name was not told")
	}

	find := fmt.Sprintf(`{"ownerId":"%s","name":"Door","objectId":"%s","objectOwnerId":"%s"}`, ownerID, scriptID, ownerID)
	m.want("object-names/find", find, `{"objectId":"`+objectID+`"}`)
	m.names.holder.OwnerOnly = true
	m.want("object-names/find", find, `{"objectId":""}`)
	m.names.confirmed = true
	m.want("object-names/find", find, `{"objectId":"`+objectID+`"}`)
	m.want("object-names/find", strings.Replace(find, `"objectOwnerId":"`+ownerID, `"objectOwnerId":"`+hereID, 1), `{"objectId":""}`)

	m.want("object-names/move", fmt.Sprintf(`{"regionId":"%s","objectIds":["%s"]}`, thereID, objectID), `{"result":0}`)
	if fmt.Sprint(m.names.moved) != fmt.Sprint([]string{hereID, thereID, objectID}) {
		t.Fatalf("moved %v", m.names.moved)
	}
	if response := m.post(hereID, "here-key", "object-names/move", fmt.Sprintf(`{"regionId":"%s","objectIds":[]}`, ownerID)); response.Code != http.StatusBadRequest {
		t.Fatalf("moving to no region = %d", response.Code)
	}
}
