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
)

// Friends. An offer travels as an instant message (see instantMessagesRoot)
// and is kept until it is answered; the answer, and everything that happens to
// a friendship after, comes here from the region of whoever did it. What the
// other side should know is passed to the region they are in, and someone who
// is offline finds it in the list their next login carries.

const (
	imDialogFriendshipOffered  = 38
	imDialogFriendshipAccepted = 39
)

const (
	friendOnline  = "online"
	friendOffline = "offline"
	friendRemoved = "removed"
	friendRights  = "rights"
)

// friendNotice is what a region is told of one user's friend.
type friendNotice struct {
	ToUserID string `json:"toUserId"`
	FriendID string `json:"friendId"`
	Kind     string `json:"kind"`
	// What the friend now lets the user do, for Kind "rights".
	Rights int `json:"rights"`
}

type friendRequest struct {
	// The name of the user acting, as their viewer shows it.
	Name   string `json:"name"`
	Rights int    `json:"rights"`
}

type friendRightsResult struct {
	Rights int `json:"rights"`
}

// hidingFriends is who of a user's friends does not let them see when they
// are online.
type hidingFriends struct {
	Friends []onlineFriend `json:"friends"`
}

// friendsByUser serves POST /api/v1/friends/{userId}/{friendId}/{action},
// where the action is accept, decline, remove or rights, and
// GET /api/v1/friends/{userId}/hiding,
// GET /api/v1/friends/{userId}/{friendId}/location and
// GET /api/v1/friends/{userId}/{otherId}/online, which is for anyone.
func (a *API) friendsByUser(w http.ResponseWriter, r *http.Request) {
	parts := strings.Split(strings.TrimPrefix(r.URL.Path, "/api/v1/friends/"), "/")
	if len(parts) == 2 && validUUID(parts[0]) && parts[1] == "hiding" {
		a.friendsHiding(w, r, parts[0])
		return
	}
	if len(parts) != 3 || !validUUID(parts[0]) || !validUUID(parts[1]) {
		a.notFound(w, r)
		return
	}
	if parts[2] == "location" && r.Method == http.MethodGet {
		a.friendLocation(w, r, parts[0], parts[1])
		return
	}
	if parts[2] == "online" && r.Method == http.MethodGet {
		a.seenOnline(w, r, parts[0], parts[1])
		return
	}
	if r.Method != http.MethodPost {
		w.Header().Set("Allow", http.MethodPost)
		writeJSON(w, http.StatusMethodNotAllowed, Error{Code: "method_not_allowed", Message: "only POST is supported"})
		return
	}
	if a.friends == nil {
		writeJSON(w, http.StatusServiceUnavailable, Error{Code: "friends_unavailable", Message: "friends storage is unavailable"})
		return
	}
	userID, friendID := parts[0], parts[1]
	var request friendRequest
	if !decodeJSON(w, r, &request) {
		return
	}
	var err error
	var before, rights int
	switch parts[2] {
	case "accept":
		err = a.friends.Accept(r.Context(), userID, friendID)
	case "decline":
		err = a.friends.Decline(r.Context(), userID, friendID)
	case "remove":
		err = a.friends.Remove(r.Context(), userID, friendID)
	case "rights":
		before, rights, err = a.friends.SetRights(r.Context(), userID, friendID, request.Rights)
	default:
		a.notFound(w, r)
		return
	}
	switch {
	case errors.Is(err, friends.ErrNoOffer):
		writeJSON(w, http.StatusNotFound, Error{Code: "no_offer", Message: "that friendship was not offered"})
		return
	case errors.Is(err, friends.ErrNotFriends):
		writeJSON(w, http.StatusNotFound, Error{Code: "not_friends", Message: "those users are not friends"})
		return
	case err != nil:
		if a.logger != nil {
			a.logger.Error("change friendship", "action", parts[2], "error", err)
		}
		writeJSON(w, http.StatusInternalServerError, Error{Code: "friends_store_error", Message: "the friendship could not be changed"})
		return
	}
	// Told apart from the request, since the region that asked may be the one
	// to be told.
	switch parts[2] {
	case "accept":
		a.afterwards(r.Context(), func(ctx context.Context) {
			a.forwardInstantMessage(ctx, instantMessageRequest{FromUserID: userID, FromName: request.Name,
				ToUserID: friendID, Dialog: imDialogFriendshipAccepted})
			if a.isOnline(ctx, userID) {
				a.sendFriendNotice(ctx, friendNotice{ToUserID: friendID, FriendID: userID, Kind: friendOnline})
			}
			if a.isOnline(ctx, friendID) {
				a.sendFriendNotice(ctx, friendNotice{ToUserID: userID, FriendID: friendID, Kind: friendOnline})
			}
		})
	case "remove":
		a.afterwards(r.Context(), func(ctx context.Context) {
			a.sendFriendNotice(ctx, friendNotice{ToUserID: friendID, FriendID: userID, Kind: friendRemoved})
		})
	case "rights":
		writeJSON(w, http.StatusOK, friendRightsResult{Rights: rights})
		if before == rights {
			return
		}
		a.afterwards(r.Context(), func(ctx context.Context) {
			a.sendFriendNotice(ctx, friendNotice{ToUserID: friendID, FriendID: userID, Kind: friendRights, Rights: rights})
			if (before^rights)&friends.RightSeeOnline == 0 {
				// Being told again that a friend is online is shown as if
				// they had just arrived.
				return
			}
			seen := friendOffline
			if rights&friends.RightSeeOnline != 0 && a.isOnline(ctx, userID) {
				seen = friendOnline
			}
			a.sendFriendNotice(ctx, friendNotice{ToUserID: friendID, FriendID: userID, Kind: seen})
		})
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (a *API) friendsHiding(w http.ResponseWriter, r *http.Request, userID string) {
	if r.Method != http.MethodGet {
		w.Header().Set("Allow", http.MethodGet)
		writeJSON(w, http.StatusMethodNotAllowed, Error{Code: "method_not_allowed", Message: "only GET is supported"})
		return
	}
	if a.friends == nil {
		writeJSON(w, http.StatusServiceUnavailable, Error{Code: "friends_unavailable", Message: "friends storage is unavailable"})
		return
	}
	list, err := a.friends.List(r.Context(), userID)
	if err != nil {
		if a.logger != nil {
			a.logger.Error("list hiding friends", "error", err)
		}
		writeJSON(w, http.StatusInternalServerError, Error{Code: "friends_store_error", Message: "friends could not be read"})
		return
	}
	result := hidingFriends{Friends: make([]onlineFriend, 0)}
	for _, friend := range list {
		if friend.RightsHeld&friends.RightSeeOnline == 0 {
			result.Friends = append(result.Friends, onlineFriend{UserID: friend.UserID})
		}
	}
	writeJSON(w, http.StatusOK, result)
}

// seenOnline says whether someone is online as a user may see it: a friend who
// hides from them is not.
func (a *API) seenOnline(w http.ResponseWriter, r *http.Request, userID, otherID string) {
	writeJSON(w, http.StatusOK, struct {
		Online bool `json:"online"`
	}{a.isOnline(r.Context(), otherID) && !a.hidesFrom(r.Context(), otherID, userID)})
}

// friendPlace is where a friend is, in metres across the whole grid.
type friendPlace struct {
	X float64 `json:"x"`
	Y float64 `json:"y"`
}

// friendLocation says where a friend is to someone they let see them on the
// map. Every reason it cannot is the same answer, or asking would tell a
// friend who hides from one who is offline.
func (a *API) friendLocation(w http.ResponseWriter, r *http.Request, userID, friendID string) {
	if a.friends == nil {
		writeJSON(w, http.StatusServiceUnavailable, Error{Code: "friends_unavailable", Message: "friends storage is unavailable"})
		return
	}
	list, err := a.friends.List(r.Context(), userID)
	if err != nil {
		if a.logger != nil {
			a.logger.Error("read who a friend lets see them", "error", err)
		}
		writeJSON(w, http.StatusInternalServerError, Error{Code: "friends_store_error", Message: "friends could not be read"})
		return
	}
	for _, friend := range list {
		if !strings.EqualFold(friend.UserID, friendID) || friend.RightsHeld&friends.RightSeeOnMap == 0 {
			continue
		}
		if place, ok := a.whereIs(r.Context(), friend.UserID); ok {
			writeJSON(w, http.StatusOK, place)
			return
		}
	}
	writeJSON(w, http.StatusNotFound, Error{Code: "location_unknown", Message: "that user's location is not known"})
}

// whereIs asks the region a user is in where they are.
func (a *API) whereIs(ctx context.Context, userID string) (friendPlace, bool) {
	var place friendPlace
	if a.presence == nil || a.regions == nil || a.serviceToken == "" {
		return place, false
	}
	where, err := a.presence.Get(ctx, userID)
	if err != nil {
		return place, false
	}
	region, err := a.regions.Get(ctx, where.RegionID)
	if err != nil || strings.TrimSpace(region.PublicEndpoint) == "" || !region.LeaseExpiresAt.After(time.Now()) {
		return place, false
	}
	endpoint, err := url.JoinPath(region.PublicEndpoint, "api", "v1", "agent-locations", userID)
	if err != nil {
		return place, false
	}
	callCtx, cancel := context.WithTimeout(ctx, 3*time.Second)
	defer cancel()
	request, err := http.NewRequestWithContext(callCtx, http.MethodGet, endpoint, nil)
	if err != nil {
		return place, false
	}
	request.Header.Set("Authorization", "Bearer "+a.serviceToken)
	response, err := a.outfitHTTP.Do(request)
	if err != nil {
		if a.logger != nil {
			a.logger.Warn("friend could not be located", "regionId", where.RegionID, "error", err)
		}
		return place, false
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		return place, false
	}
	return place, json.NewDecoder(io.LimitReader(response.Body, 4096)).Decode(&place) == nil
}

// hidesFrom says whether a user is a friend of another and does not let them
// see when they are online. When that cannot be read they are taken to.
func (a *API) hidesFrom(ctx context.Context, userID, fromUserID string) bool {
	if a.friends == nil {
		return false
	}
	hides, err := friends.Hides(ctx, a.friends, userID, fromUserID)
	if err != nil {
		if a.logger != nil {
			a.logger.Error("read whether a friend hides", "error", err)
		}
		return true
	}
	return hides
}

// afterwards runs what follows from a request already answered.
func (a *API) afterwards(ctx context.Context, do func(context.Context)) {
	go func() {
		callCtx, cancel := context.WithTimeout(context.WithoutCancel(ctx), 15*time.Second)
		defer cancel()
		do(callCtx)
	}()
}

// expectHeartbeat tells a user's friends they have gone if no region says
// otherwise in time. Someone whose viewer or region crashed never logs out, and
// would be shown online for ever.
func (a *API) expectHeartbeat(userID string, within time.Duration) {
	if a.friends == nil {
		return
	}
	a.heartbeatMutex.Lock()
	defer a.heartbeatMutex.Unlock()
	if timer := a.heartbeats[userID]; timer != nil {
		timer.Stop()
	}
	if a.heartbeats == nil {
		a.heartbeats = make(map[string]*time.Timer)
	}
	var timer *time.Timer
	timer = time.AfterFunc(within, func() {
		a.heartbeatMutex.Lock()
		current := a.heartbeats[userID] == timer
		if current {
			delete(a.heartbeats, userID)
		}
		a.heartbeatMutex.Unlock()
		if current && !a.isOnline(context.Background(), userID) {
			a.tellFriends(context.Background(), userID, friendOffline)
		}
	})
	a.heartbeats[userID] = timer
}

func (a *API) stopExpecting(userID string) {
	a.heartbeatMutex.Lock()
	defer a.heartbeatMutex.Unlock()
	if timer := a.heartbeats[userID]; timer != nil {
		timer.Stop()
		delete(a.heartbeats, userID)
	}
}

func (a *API) isOnline(ctx context.Context, userID string) bool {
	if a.presence == nil {
		return false
	}
	_, err := a.presence.Get(ctx, userID)
	return err == nil
}

// friendsOnline lists a user's friends who are online and let them see it.
func (a *API) friendsOnline(ctx context.Context, userID string) ([]string, error) {
	list, err := a.friends.List(ctx, userID)
	if err != nil {
		return nil, err
	}
	online := make([]string, 0)
	for _, friend := range list {
		if friend.RightsHeld&friends.RightSeeOnline != 0 && a.isOnline(ctx, friend.UserID) {
			online = append(online, friend.UserID)
		}
	}
	return online, nil
}

// tellFriends tells the friends a user lets see it that they came or went.
func (a *API) tellFriends(ctx context.Context, userID, kind string) {
	if a.friends == nil {
		return
	}
	a.afterwards(ctx, func(ctx context.Context) {
		list, err := a.friends.List(ctx, userID)
		if err != nil {
			if a.logger != nil {
				a.logger.Error("list friends to tell", "error", err)
			}
			return
		}
		for _, friend := range list {
			if friend.RightsGiven&friends.RightSeeOnline != 0 {
				a.sendFriendNotice(ctx, friendNotice{ToUserID: friend.UserID, FriendID: userID, Kind: kind})
			}
		}
	})
}

// sendFriendNotice hands a notice to the region its user is in; one who is
// offline needs none.
func (a *API) sendFriendNotice(ctx context.Context, notice friendNotice) {
	if a.presence == nil || a.regions == nil || a.serviceToken == "" {
		return
	}
	where, err := a.presence.Get(ctx, notice.ToUserID)
	if err != nil {
		return
	}
	region, err := a.regions.Get(ctx, where.RegionID)
	if err != nil || strings.TrimSpace(region.PublicEndpoint) == "" || !region.LeaseExpiresAt.After(time.Now()) {
		return
	}
	endpoint, err := url.JoinPath(region.PublicEndpoint, "api", "v1", "friend-notices")
	if err != nil {
		return
	}
	body, err := json.Marshal(notice)
	if err != nil {
		return
	}
	callCtx, cancel := context.WithTimeout(ctx, 3*time.Second)
	defer cancel()
	request, err := http.NewRequestWithContext(callCtx, http.MethodPost, endpoint, bytes.NewReader(body))
	if err != nil {
		return
	}
	request.Header.Set("Authorization", "Bearer "+a.serviceToken)
	request.Header.Set("Content-Type", "application/json")
	response, err := a.outfitHTTP.Do(request)
	if err != nil {
		if a.logger != nil {
			a.logger.Warn("friend notice could not be delivered", "kind", notice.Kind, "regionId", where.RegionID, "error", err)
		}
		return
	}
	defer response.Body.Close()
	_, _ = io.Copy(io.Discard, io.LimitReader(response.Body, 4096))
}
