package httpapi

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"net/url"
	"strings"
	"time"

	"github.com/homeworldz/server/grid/internal/friends"
	"github.com/homeworldz/server/grid/internal/identity"
	"github.com/homeworldz/server/grid/internal/presence"
)

// Instant messages between people in viewers. A region delivers a message
// itself when the recipient is in it; any other message comes here, and the
// grid either hands it to the region the recipient is in or keeps it for
// their next login. The stored backlog is the same one the grid channel
// replays to the Homeworldz client, so a message waits for whichever of the
// two the recipient opens first.

const (
	// The dialogs a viewer uses for a conversation between two people:
	// the message itself, the two that say someone is typing, and
	// a do-not-disturb viewer's automatic answer.
	imDialogMessage     = 0
	imDialogBusy        = 20
	imDialogTypingStart = 41
	imDialogTypingStop  = 42
	// A viewer's own limit on a message.
	imMaxMessageBytes = 1023
)

type instantMessageRequest struct {
	FromUserID string `json:"fromUserId"`
	FromName   string `json:"fromName"`
	ToUserID   string `json:"toUserId"`
	// The region asking, which has already looked for the recipient at
	// home. Presence naming that region is taken as out of date.
	FromRegionID string `json:"fromRegionId"`
	Dialog       int    `json:"dialog"`
	Message      string `json:"message"`
}

type instantMessageResult struct {
	Delivered bool `json:"delivered"`
	Stored    bool `json:"stored"`
	// The recipient is in the world, whether or not they could be reached
	// just now: a stored message then follows within the minute.
	Online bool `json:"online"`
	// The recipient does not let the sender see when they are online, so the
	// sender is to be told that they are not, whatever became of the message.
	StatusHidden bool `json:"statusHidden"`
}

type storedInstantMessage struct {
	ID         string `json:"id"`
	FromUserID string `json:"fromUserId"`
	FromName   string `json:"fromName"`
	Message    string `json:"message"`
	// Seconds since the epoch, which is how a viewer is told when a
	// message kept for it was sent.
	SentAt int64 `json:"sentAt"`
}

type retrievedInstantMessages struct {
	Messages []storedInstantMessage `json:"messages"`
	// Offers of friendship not yet shown, or at a login all not yet answered.
	Offers []storedInstantMessage `json:"offers"`
	// At a login, the friends who are online.
	OnlineFriends []onlineFriend `json:"onlineFriends"`
}

type onlineFriend struct {
	UserID string `json:"userId"`
}

// instantMessagesRoot serves POST /api/v1/instant-messages.
func (a *API) instantMessagesRoot(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		w.Header().Set("Allow", http.MethodPost)
		writeJSON(w, http.StatusMethodNotAllowed, Error{Code: "method_not_allowed", Message: "only POST is supported"})
		return
	}
	if a.identity == nil {
		identityUnavailable(w)
		return
	}
	var request instantMessageRequest
	if !decodeJSON(w, r, &request) {
		return
	}
	// All but the message itself are news only while they are happening.
	passing := request.Dialog == imDialogTypingStart || request.Dialog == imDialogTypingStop ||
		request.Dialog == imDialogBusy
	offer := request.Dialog == imDialogFriendshipOffered
	if request.Dialog != imDialogMessage && !passing && !offer {
		writeJSON(w, http.StatusBadRequest, Error{Code: "invalid_dialog", Message: "dialog must be a message, a typing notice or a friendship offer"})
		return
	}
	if !validUUID(request.FromUserID) || !validUUID(request.ToUserID) ||
		(request.FromRegionID != "" && !validUUID(request.FromRegionID)) {
		writeJSON(w, http.StatusBadRequest, Error{Code: "invalid_instant_message", Message: "fromUserId and toUserId must be UUIDs"})
		return
	}
	if len(request.Message) > imMaxMessageBytes || (request.Dialog == imDialogMessage && strings.TrimSpace(request.Message) == "") {
		writeJSON(w, http.StatusBadRequest, Error{Code: "invalid_message", Message: "message must be 1-1023 bytes"})
		return
	}
	if _, err := a.identity.FindUser(r.Context(), request.ToUserID); errors.Is(err, identity.ErrUserNotFound) {
		writeJSON(w, http.StatusNotFound, Error{Code: "user_not_found", Message: "user was not found"})
		return
	} else if err != nil {
		writeJSON(w, http.StatusInternalServerError, Error{Code: "identity_store_error", Message: "user lookup failed"})
		return
	}

	if offer {
		// Kept first: the answer to an offer must find it.
		if a.friends == nil || request.FromUserID == request.ToUserID {
			writeJSON(w, http.StatusBadRequest, Error{Code: "invalid_offer", Message: "friendship cannot be offered here"})
			return
		}
		if err := a.friends.Offer(r.Context(), request.FromUserID, request.ToUserID, request.Message); errors.Is(err, friends.ErrAlreadyFriends) {
			writeJSON(w, http.StatusConflict, Error{Code: "already_friends", Message: "those users are already friends"})
			return
		} else if err != nil {
			if a.logger != nil {
				a.logger.Error("store friendship offer", "error", err)
			}
			writeJSON(w, http.StatusInternalServerError, Error{Code: "friends_store_error", Message: "the offer could not be stored"})
			return
		}
	}

	var result instantMessageResult
	result.Delivered, result.Online = a.forwardInstantMessage(r.Context(), request)
	if !passing && !offer {
		result.StatusHidden = a.hidesFrom(r.Context(), request.ToUserID, request.FromUserID)
	}
	if offer {
		result.Stored = true
		if result.Delivered {
			if err := a.friends.MarkShown(r.Context(), request.FromUserID, request.ToUserID); err != nil && a.logger != nil {
				a.logger.Error("mark friendship offer shown", "error", err)
			}
		}
	} else if !result.Delivered && !passing && a.messages != nil {
		if _, err := a.messages.Create(r.Context(), request.FromUserID, request.ToUserID, request.Message); err != nil {
			if a.logger != nil {
				a.logger.Error("store instant message", "error", err)
			}
		} else {
			result.Stored = true
		}
	}
	writeJSON(w, http.StatusOK, result)
}

// forwardInstantMessage hands a message to the region the recipient is in,
// and says whether that region took it and whether they are online at all.
func (a *API) forwardInstantMessage(ctx context.Context, message instantMessageRequest) (delivered, online bool) {
	if a.presence == nil || a.regions == nil || a.serviceToken == "" {
		return false, false
	}
	where, err := a.presence.Get(ctx, message.ToUserID)
	if err != nil || time.Since(where.LastSeenAt) > presence.StaleAfter {
		return false, false
	}
	if where.RegionID == message.FromRegionID {
		return false, true
	}
	region, err := a.regions.Get(ctx, where.RegionID)
	if err != nil || strings.TrimSpace(region.PublicEndpoint) == "" || !region.LeaseExpiresAt.After(time.Now()) {
		return false, true
	}
	endpoint, err := url.JoinPath(region.PublicEndpoint, "api", "v1", "instant-messages")
	if err != nil {
		return false, true
	}
	body, err := json.Marshal(message)
	if err != nil {
		return false, true
	}
	callCtx, cancel := context.WithTimeout(ctx, 3*time.Second)
	defer cancel()
	request, err := http.NewRequestWithContext(callCtx, http.MethodPost, endpoint, bytes.NewReader(body))
	if err != nil {
		return false, true
	}
	request.Header.Set("Authorization", "Bearer "+a.serviceToken)
	request.Header.Set("Content-Type", "application/json")
	response, err := a.outfitHTTP.Do(request)
	if err != nil {
		return false, true
	}
	defer response.Body.Close()
	_, _ = io.Copy(io.Discard, io.LimitReader(response.Body, 4096))
	return response.StatusCode == http.StatusNoContent, true
}

// instantMessagesByUser serves POST /api/v1/instant-messages/{userId}/retrieve:
// everything kept for a user, oldest first, marked as handed over. With
// ?login=1, for a viewer that has just arrived, also who of their friends is
// online and every offer of friendship they have not answered.
func (a *API) instantMessagesByUser(w http.ResponseWriter, r *http.Request) {
	userID, found := strings.CutSuffix(strings.TrimPrefix(r.URL.Path, "/api/v1/instant-messages/"), "/retrieve")
	if !found || !validUUID(userID) {
		a.notFound(w, r)
		return
	}
	if r.Method != http.MethodPost {
		w.Header().Set("Allow", http.MethodPost)
		writeJSON(w, http.StatusMethodNotAllowed, Error{Code: "method_not_allowed", Message: "only POST is supported"})
		return
	}
	result := retrievedInstantMessages{Messages: make([]storedInstantMessage, 0),
		Offers: make([]storedInstantMessage, 0), OnlineFriends: make([]onlineFriend, 0)}
	if a.identity == nil {
		writeJSON(w, http.StatusOK, result)
		return
	}
	names := make(map[string]string)
	nameOf := func(id string) string {
		name, known := names[id]
		if !known {
			if user, err := a.identity.FindUser(r.Context(), id); err == nil {
				name = user.Username
			}
			names[id] = name
		}
		return name
	}
	if a.friends != nil {
		login := r.URL.Query().Get("login") == "1"
		offers, err := a.friends.Offers(r.Context(), userID, login)
		if err != nil {
			writeJSON(w, http.StatusInternalServerError, Error{Code: "friends_store_error", Message: "friendship offers could not be read"})
			return
		}
		for _, offer := range offers {
			result.Offers = append(result.Offers, storedInstantMessage{FromUserID: offer.FromUserID,
				FromName: nameOf(offer.FromUserID), Message: offer.Message, SentAt: offer.OfferedAt.Unix()})
			if err := a.friends.MarkShown(r.Context(), offer.FromUserID, userID); err != nil {
				writeJSON(w, http.StatusInternalServerError, Error{Code: "friends_store_error", Message: "friendship offers could not be marked"})
				return
			}
		}
		if login {
			online, err := a.friendsOnline(r.Context(), userID)
			if err != nil {
				writeJSON(w, http.StatusInternalServerError, Error{Code: "friends_store_error", Message: "friends could not be read"})
				return
			}
			for _, id := range online {
				result.OnlineFriends = append(result.OnlineFriends, onlineFriend{UserID: id})
			}
		}
	}
	if a.messages == nil {
		writeJSON(w, http.StatusOK, result)
		return
	}
	const batchSize = 100
	for {
		backlog, err := a.messages.Undelivered(r.Context(), userID, batchSize)
		if err != nil {
			writeJSON(w, http.StatusInternalServerError, Error{Code: "message_store_error", Message: "stored messages could not be read"})
			return
		}
		if len(backlog) == 0 {
			break
		}
		handed := make([]string, 0, len(backlog))
		for _, stored := range backlog {
			result.Messages = append(result.Messages, storedInstantMessage{
				ID: stored.ID, FromUserID: stored.FromUserID, FromName: nameOf(stored.FromUserID),
				Message: stored.Message, SentAt: stored.SentAt.Unix()})
			handed = append(handed, stored.ID)
		}
		// Unmarked messages would come back in the next batch for ever.
		if err := a.messages.MarkDelivered(r.Context(), handed); err != nil {
			writeJSON(w, http.StatusInternalServerError, Error{Code: "message_store_error", Message: "stored messages could not be marked"})
			return
		}
		if len(backlog) < batchSize {
			break
		}
	}
	writeJSON(w, http.StatusOK, result)
}
