package httpapi

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/messages"
	"github.com/homeworldz/server/grid/internal/regions"
)

type memoryMessageStore struct{ stored []messages.Message }

func (s *memoryMessageStore) Create(_ context.Context, from, to, text string) (messages.Message, error) {
	message := messages.Message{ID: fmt.Sprintf("50000000-0000-4000-8000-%012d", len(s.stored)+1),
		FromUserID: from, ToUserID: to, Message: text, SentAt: time.Unix(int64(1000+len(s.stored)), 0)}
	s.stored = append(s.stored, message)
	return message, nil
}

func (s *memoryMessageStore) Undelivered(_ context.Context, to string, limit int) ([]messages.Message, error) {
	result := make([]messages.Message, 0)
	for _, message := range s.stored {
		if message.ToUserID == to && message.DeliveredAt == nil && len(result) < limit {
			result = append(result, message)
		}
	}
	return result, nil
}

func (s *memoryMessageStore) MarkDelivered(_ context.Context, ids []string) error {
	now := time.Now()
	for _, id := range ids {
		for index := range s.stored {
			if s.stored[index].ID == id {
				s.stored[index].DeliveredAt = &now
			}
		}
	}
	return nil
}

// A region that answers whatever status it is given, and keeps what it was sent.
type answeringRegion struct {
	status int
	urls   []string
	bodies []string
	auth   string
}

func (t *answeringRegion) RoundTrip(request *http.Request) (*http.Response, error) {
	body, _ := io.ReadAll(request.Body)
	t.urls = append(t.urls, request.URL.String())
	t.bodies = append(t.bodies, string(body))
	t.auth = request.Header.Get("Authorization")
	return &http.Response{StatusCode: t.status, Body: http.NoBody, Request: request}, nil
}

func TestInstantMessagesReachTheRecipientsRegionOrWait(t *testing.T) {
	const homeRegion = "30000000-0000-4000-8000-000000000001"
	const otherRegion = "30000000-0000-4000-8000-000000000002"
	ctx := context.Background()
	identities := newMemoryIdentityStore()
	sender, err := identities.CreateUser(ctx, "im.sender", "development-password")
	if err != nil {
		t.Fatal(err)
	}
	recipient, err := identities.CreateUser(ctx, "im.recipient", "development-password")
	if err != nil {
		t.Fatal(err)
	}
	presences := newMemoryPresenceStore()
	regionStore := newMemoryRegionStore()
	if _, err := regionStore.RegisterProvisioned(ctx, homeRegion, regions.Registration{
		Name: "Welcome", GridX: 1000, GridY: 1000, LeaseDuration: time.Hour,
		PublicEndpoint: "http://region.invalid:42011", ViewerPort: 42012}); err != nil {
		t.Fatal(err)
	}
	// The memory store keeps its own clock; the lease is judged on the real one.
	for id, region := range regionStore.regions {
		region.LeaseExpiresAt = time.Now().Add(time.Hour)
		regionStore.regions[id] = region
	}
	store := &memoryMessageStore{}
	region := &answeringRegion{status: http.StatusNoContent}
	handler := New(checker{}, "test", Options{Identity: identities, Presence: presences, Regions: regionStore,
		Messages: store, ServiceToken: "secret", OutfitHTTPClient: &http.Client{Transport: region}})
	call := func(path, body string) *httptest.ResponseRecorder {
		t.Helper()
		request := httptest.NewRequest(http.MethodPost, path, strings.NewReader(body))
		request.Header.Set("Authorization", "Bearer secret")
		response := httptest.NewRecorder()
		handler.ServeHTTP(response, request)
		return response
	}
	send := func(from string, dialog int, text string) instantMessageResult {
		t.Helper()
		body, _ := json.Marshal(instantMessageRequest{FromUserID: sender.ID, FromName: "Im Sender",
			ToUserID: recipient.ID, FromRegionID: from, Dialog: dialog, Message: text})
		response := call("/api/v1/instant-messages", string(body))
		if response.Code != http.StatusOK {
			t.Fatalf("send status = %d: %s", response.Code, response.Body.String())
		}
		var result instantMessageResult
		if err := json.Unmarshal(response.Body.Bytes(), &result); err != nil {
			t.Fatal(err)
		}
		return result
	}

	// Nobody online: a message waits, and someone typing does not.
	if got := send(otherRegion, imDialogMessage, "first"); got.Delivered || !got.Stored || got.Online {
		t.Fatalf("offline message = %+v", got)
	}
	if got := send(otherRegion, imDialogTypingStart, "typing"); got.Delivered || got.Stored {
		t.Fatalf("offline typing = %+v", got)
	}
	if len(region.urls) != 0 {
		t.Fatalf("a region was called for someone offline: %v", region.urls)
	}

	// Online elsewhere: handed to that region with the grid's credential.
	if _, err := presences.Update(ctx, recipient.ID, homeRegion); err != nil {
		t.Fatal(err)
	}
	for id, value := range presences.values {
		value.LastSeenAt = time.Now()
		presences.values[id] = value
	}
	if got := send(otherRegion, imDialogMessage, "second"); !got.Delivered || got.Stored || !got.Online {
		t.Fatalf("online message = %+v", got)
	}
	if len(region.urls) != 1 || region.urls[0] != "http://region.invalid:42011/api/v1/instant-messages" ||
		region.auth != "Bearer secret" || !strings.Contains(region.bodies[0], `"second"`) {
		t.Fatalf("region was sent %v %v", region.urls, region.bodies)
	}

	// The region that asked has already looked, so it is not asked back.
	if got := send(homeRegion, imDialogMessage, "third"); got.Delivered || !got.Stored || !got.Online || len(region.urls) != 1 {
		t.Fatalf("message from the presence region = %+v, calls %d", got, len(region.urls))
	}
	// A region that does not have them after all leaves the message to wait.
	region.status = http.StatusNotFound
	if got := send(otherRegion, imDialogMessage, "fourth"); got.Delivered || !got.Stored || !got.Online {
		t.Fatalf("refused message = %+v", got)
	}

	for name, body := range map[string]string{
		"empty message": `{"fromUserId":"` + sender.ID + `","toUserId":"` + recipient.ID + `","dialog":0,"message":" "}`,
		"other dialog":  `{"fromUserId":"` + sender.ID + `","toUserId":"` + recipient.ID + `","dialog":3,"message":"x"}`,
		"bad recipient": `{"fromUserId":"` + sender.ID + `","toUserId":"nobody","dialog":0,"message":"x"}`,
	} {
		if response := call("/api/v1/instant-messages", body); response.Code != http.StatusBadRequest {
			t.Fatalf("%s status = %d", name, response.Code)
		}
	}
	if response := call("/api/v1/instant-messages", `{"fromUserId":"`+sender.ID+
		`","toUserId":"99999999-0000-4000-8000-000000000001","dialog":0,"message":"x"}`); response.Code != http.StatusNotFound {
		t.Fatalf("unknown recipient status = %d", response.Code)
	}

	// What waited comes back once, in order, with who sent it.
	retrieve := func() []storedInstantMessage {
		t.Helper()
		response := call("/api/v1/instant-messages/"+recipient.ID+"/retrieve", "")
		if response.Code != http.StatusOK {
			t.Fatalf("retrieve status = %d: %s", response.Code, response.Body.String())
		}
		var result retrievedInstantMessages
		if err := json.Unmarshal(response.Body.Bytes(), &result); err != nil {
			t.Fatal(err)
		}
		return result.Messages
	}
	waited := retrieve()
	if len(waited) != 3 || waited[0].Message != "first" || waited[1].Message != "third" ||
		waited[2].Message != "fourth" || waited[0].FromName != sender.Username ||
		waited[0].FromUserID != sender.ID || waited[0].SentAt != 1000 {
		t.Fatalf("retrieved %+v", waited)
	}
	if again := retrieve(); len(again) != 0 {
		t.Fatalf("retrieved twice: %+v", again)
	}
}
