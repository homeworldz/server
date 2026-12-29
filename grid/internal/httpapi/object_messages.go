package httpapi

import (
	"bytes"
	"context"
	"crypto/hmac"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"net"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/homeworldz/server/grid/internal/identifier"
	"github.com/homeworldz/server/grid/internal/objectnames"
)

// The grid's half of object messaging (ADR 0041). Every route here is under
// /api/v1/region-runtime/{id}/, so the region is the one whose access key
// came with the call, and nothing in a body says otherwise.

// The HW_* results of falcon/tools/homeworldz.json that the grid gives.
const (
	messageOK          = 0
	messageNotFound    = -1
	messageBusy        = -2
	messageInvalid     = -3
	messageLimit       = -4
	messageInUse       = -5
	messageUnreachable = -6
	messageUnknown     = -7
)

const (
	maxObjectNameBytes    = 63
	maxObjectMessageBytes = 1024
	// All of these fit in the five seconds a script waits.
	objectMessageBudget   = 4500 * time.Millisecond
	objectDeliveryTimeout = 3 * time.Second
	// A message for an object that is crossing finds nobody where the name
	// still points, until the region it left says where it went.
	objectMoveWait = 2 * time.Second
	objectMovePoll = 200 * time.Millisecond
)

type objectName struct {
	OwnerID   string `json:"ownerId"`
	Name      string `json:"name"`
	ObjectID  string `json:"objectId"`
	ScriptID  string `json:"scriptId"`
	OwnerOnly bool   `json:"ownerOnly,omitempty"`
	Scope     int    `json:"scope,omitempty"`
}

func (n objectName) stored() objectnames.Name {
	return objectnames.Name{OwnerID: n.OwnerID, Name: n.Name, ObjectID: n.ObjectID,
		ScriptID: n.ScriptID, OwnerOnly: n.OwnerOnly, Scope: n.Scope}
}

func (n objectName) valid() bool {
	return validUUID(n.OwnerID) && validUUID(n.ObjectID) && validUUID(n.ScriptID) &&
		validObjectName(n.Name) && validNameScope(n.Scope)
}

func validNameScope(scope int) bool {
	return scope == objectnames.ScopeGrid || scope == objectnames.ScopeNearby
}

func validObjectName(name string) bool {
	return name != "" && len(name) <= maxObjectNameBytes && utf8.ValidString(name) && !strings.ContainsRune(name, 0)
}

type objectResult struct {
	Result int `json:"result"`
}

// objectDelivery is what the grid posts to a region. Text a script chose is
// in base64, which is what a []byte is in JSON.
type objectDelivery struct {
	Kind         string `json:"kind"`
	RegionID     string `json:"regionId,omitempty"`
	ObjectID     string `json:"objectId,omitempty"`
	ScriptID     string `json:"scriptId,omitempty"`
	OwnerID      string `json:"ownerId,omitempty"`
	ToOwnerID    string `json:"toOwnerId,omitempty"`
	ToName       []byte `json:"toName,omitempty"`
	ToScope      int    `json:"toScope,omitempty"`
	ToObjectID   string `json:"toObjectId,omitempty"`
	ToScriptID   string `json:"toScriptId,omitempty"`
	MessageBytes []byte `json:"message,omitempty"`
}

func (a *API) objectStoreFailed(w http.ResponseWriter, err error) {
	a.logger.Error("object names", "error", err)
	writeJSON(w, http.StatusServiceUnavailable, Error{Code: "object_names_unavailable",
		Message: "the object name registry cannot be reached"})
}

// regionObjectNames serves POST /api/v1/region-runtime/{id}/object-names/{action}.
func (a *API) regionObjectNames(w http.ResponseWriter, r *http.Request, regionID, action string) {
	switch action {
	case "register":
		var request objectName
		if !decodeJSON(w, r, &request) {
			return
		}
		if !request.valid() {
			writeJSON(w, http.StatusOK, objectResult{messageInvalid})
			return
		}
		outcome, lost, err := a.objectNames.Register(r.Context(), regionID, request.stored())
		if err != nil {
			a.objectStoreFailed(w, err)
			return
		}
		if lost != "" {
			// Best effort: the region also learns it from its next sync.
			ctx := context.WithoutCancel(r.Context())
			go a.deliverToRegion(ctx, lost, objectDelivery{Kind: "lost",
				ToOwnerID: request.OwnerID, ToName: []byte(request.Name)})
		}
		result := map[objectnames.Outcome]int{objectnames.Registered: messageOK, objectnames.InUse: messageInUse,
			objectnames.LimitReached: messageLimit, objectnames.UnknownOwner: messageInvalid}[outcome]
		writeJSON(w, http.StatusOK, objectResult{result})
	case "release":
		var request objectName
		if !decodeJSON(w, r, &request) {
			return
		}
		if !request.valid() {
			writeJSON(w, http.StatusOK, objectResult{messageInvalid})
			return
		}
		removed, err := a.objectNames.Release(r.Context(), regionID, request.stored())
		if err != nil {
			a.objectStoreFailed(w, err)
			return
		}
		result := messageOK
		if !removed {
			result = messageNotFound
		}
		writeJSON(w, http.StatusOK, objectResult{result})
	case "find":
		a.findObjectName(w, r, regionID)
	case "move":
		var request struct {
			RegionID  string   `json:"regionId"`
			ObjectIDs []string `json:"objectIds"`
		}
		if !decodeJSON(w, r, &request) {
			return
		}
		valid := validUUID(request.RegionID)
		for _, id := range request.ObjectIDs {
			valid = valid && validUUID(id)
		}
		if valid {
			_, err := a.provisioned.Get(r.Context(), request.RegionID)
			valid = err == nil
		}
		if !valid {
			writeJSON(w, http.StatusBadRequest, Error{Code: "invalid_move", Message: "the region or an object id is invalid"})
			return
		}
		if err := a.objectNames.Move(r.Context(), regionID, request.RegionID, request.ObjectIDs); err != nil {
			a.objectStoreFailed(w, err)
			return
		}
		writeJSON(w, http.StatusOK, objectResult{messageOK})
	case "sync":
		a.syncObjectNames(w, r, regionID)
	default:
		a.notFound(w, r)
	}
}

func (a *API) findObjectName(w http.ResponseWriter, r *http.Request, regionID string) {
	var request struct {
		OwnerID       string `json:"ownerId"`
		Name          string `json:"name"`
		ObjectID      string `json:"objectId"`
		ObjectOwnerID string `json:"objectOwnerId"`
		Scope         int    `json:"scope"`
	}
	if !decodeJSON(w, r, &request) {
		return
	}
	type found struct {
		ObjectID string `json:"objectId"`
	}
	if !validUUID(request.OwnerID) || !validObjectName(request.Name) ||
		!validUUID(request.ObjectID) || !validUUID(request.ObjectOwnerID) || !validNameScope(request.Scope) {
		writeJSON(w, http.StatusOK, found{})
		return
	}
	holders, err := a.nameHolders(r.Context(), regionID, request.OwnerID, request.Name, request.Scope)
	var answer found
	for _, holder := range holders {
		visible := !holder.OwnerOnly
		if !visible && strings.EqualFold(request.ObjectOwnerID, request.OwnerID) {
			visible, err = a.objectNames.Confirmed(r.Context(), regionID, request.ObjectOwnerID, request.ObjectID)
			if err != nil {
				break
			}
		}
		if visible {
			answer.ObjectID = holder.ObjectID
			break
		}
	}
	if err != nil {
		a.objectStoreFailed(w, err)
		return
	}
	writeJSON(w, http.StatusOK, answer)
}

// nameHolders is who has a name as seen from a region: for grid scope the one
// holder there is, and for nearby scope any there and in the regions sharing
// an edge with it.
func (a *API) nameHolders(ctx context.Context, regionID, ownerID, name string, scope int) ([]objectnames.Holder, error) {
	if scope == objectnames.ScopeGrid {
		holder, err := a.objectNames.Find(ctx, ownerID, name)
		if errors.Is(err, objectnames.ErrNotFound) {
			return nil, nil
		}
		if err != nil {
			return nil, err
		}
		return []objectnames.Holder{holder}, nil
	}
	source, err := a.regions.Get(ctx, regionID)
	if err != nil {
		return nil, err
	}
	placed, err := a.provisioned.Get(ctx, regionID)
	if err != nil {
		return nil, err
	}
	topology, err := a.gridTopology(ctx)
	if err != nil {
		return nil, err
	}
	near := []string{regionID}
	for _, candidate := range topology {
		if edgeBetween(source, placed.SizeX, placed.SizeY, candidate) != "" {
			near = append(near, candidate.ID)
		}
	}
	return a.objectNames.FindNearby(ctx, ownerID, name, near)
}

func (a *API) syncObjectNames(w http.ResponseWriter, r *http.Request, regionID string) {
	// Larger than decodeJSON allows: a region may hold thousands of names.
	var request struct {
		Names []objectName `json:"names"`
	}
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4*1024*1024)).Decode(&request); err != nil {
		writeJSON(w, http.StatusBadRequest, Error{Code: "invalid_json", Message: "request body must be valid JSON"})
		return
	}
	names := make([]objectnames.Name, len(request.Names))
	for index, name := range request.Names {
		if !name.valid() {
			writeJSON(w, http.StatusBadRequest, Error{Code: "invalid_name", Message: "a listed name is invalid"})
			return
		}
		names[index] = name.stored()
	}
	lost, err := a.objectNames.Sync(r.Context(), regionID, names)
	if err != nil {
		a.objectStoreFailed(w, err)
		return
	}
	writeJSON(w, http.StatusOK, struct {
		Lost []int `json:"lost"`
	}{lost})
}

// regionObjectMessages serves POST /api/v1/region-runtime/{id}/object-messages:
// one message, to the holders of a name or to a prim in a named region.
func (a *API) regionObjectMessages(w http.ResponseWriter, r *http.Request, regionID string) {
	var request struct {
		ObjectID   string `json:"objectId"`
		ScriptID   string `json:"scriptId"`
		OwnerID    string `json:"ownerId"`
		ToOwnerID  string `json:"toOwnerId"`
		ToName     string `json:"toName"`
		Scope      int    `json:"scope"`
		ToRegionID string `json:"toRegionId"`
		ToObjectID string `json:"toObjectId"`
		ToScriptID string `json:"toScriptId"`
		Message    string `json:"message"`
	}
	if !decodeJSON(w, r, &request) {
		return
	}
	named := request.ToName != ""
	if !validUUID(request.ObjectID) || !validUUID(request.ScriptID) || !validUUID(request.OwnerID) ||
		len(request.Message) > maxObjectMessageBytes ||
		(named && (!validUUID(request.ToOwnerID) || !validObjectName(request.ToName) || !validNameScope(request.Scope))) ||
		(!named && (!validUUID(request.ToRegionID) || !validUUID(request.ToObjectID) || !validUUID(request.ToScriptID))) {
		writeJSON(w, http.StatusOK, objectResult{messageInvalid})
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), objectMessageBudget)
	defer cancel()
	confirmed, err := a.objectNames.Confirmed(ctx, regionID, request.OwnerID, request.ObjectID)
	if err != nil {
		a.objectStoreFailed(w, err)
		return
	}
	delivery := objectDelivery{Kind: "message", RegionID: regionID, ObjectID: request.ObjectID,
		ScriptID: request.ScriptID, MessageBytes: []byte(request.Message)}
	if confirmed {
		delivery.OwnerID = request.OwnerID
	}
	if !named {
		delivery.ToObjectID, delivery.ToScriptID = request.ToObjectID, request.ToScriptID
		result, _ := a.deliverToRegion(ctx, request.ToRegionID, delivery)
		writeJSON(w, http.StatusOK, objectResult{result})
		return
	}
	delivery.ToOwnerID, delivery.ToName, delivery.ToScope = request.ToOwnerID, []byte(request.ToName), request.Scope
	result, err := a.deliverToName(ctx, regionID, delivery)
	if err != nil {
		a.objectStoreFailed(w, err)
		return
	}
	writeJSON(w, http.StatusOK, objectResult{result})
}

// deliverToName sends to every holder of a name as seen from a region. One
// whose region answers that it is not there took nothing, and is likely on its
// way to another, so for a while the name is looked up again and followed. No
// script is sent the message twice, however it moves meanwhile.
func (a *API) deliverToName(ctx context.Context, regionID string, delivery objectDelivery) (int, error) {
	type outcome struct {
		holder objectnames.Holder
		result int
		held   bool
	}
	waitUntil := time.Now().Add(objectMoveWait)
	best := messageNotFound
	reached := map[string]bool{} // scripts whose region had them
	missing := map[string]bool{} // regions that did not have a holder they were said to
	for {
		holders, err := a.nameHolders(ctx, regionID, delivery.ToOwnerID, string(delivery.ToName), delivery.ToScope)
		if err != nil {
			if ctx.Err() != nil {
				return best, nil
			}
			return 0, err
		}
		outcomes := make(chan outcome, len(holders))
		sent, waiting := 0, false
		for _, holder := range holders {
			if reached[holder.ObjectID+holder.ScriptID] {
				continue
			}
			if missing[holder.RegionID] {
				waiting = true
				continue
			}
			sent++
			go func() {
				result, held := a.deliverToRegion(ctx, holder.RegionID, delivery)
				outcomes <- outcome{holder, result, held}
			}()
		}
		for ; sent > 0; sent-- {
			got := <-outcomes
			if got.result == messageNotFound && !got.held {
				missing[got.holder.RegionID] = true
				waiting = true
				continue
			}
			reached[got.holder.ObjectID+got.holder.ScriptID] = true
			best = betterResult(best, got.result)
		}
		if !waiting || time.Now().After(waitUntil) {
			return best, nil
		}
		select {
		case <-ctx.Done():
			return best, nil
		case <-time.After(objectMovePoll):
		}
	}
}

// betterResult is what a sender is told of two holders: that one took the
// message, or else that one may have, or else what is most worth acting on.
func betterResult(first, second int) int {
	for _, result := range []int{messageOK, messageUnknown, messageBusy, messageUnreachable} {
		if first == result || second == result {
			return result
		}
	}
	return messageNotFound
}

// deliverToRegion posts a delivery to a region, signed so that the region can
// tell it from one another region made up. It returns what the region did
// with it, and whether the region has what it was addressed to.
func (a *API) deliverToRegion(ctx context.Context, regionID string, delivery objectDelivery) (int, bool) {
	region, err := a.regions.Get(ctx, regionID)
	if err != nil {
		return messageUnreachable, false
	}
	key, err := a.provisioned.AccessKeyHash(ctx, region.ID)
	if err != nil {
		return messageUnreachable, false
	}
	id, err := identifier.NewUUID()
	if err != nil {
		return messageUnreachable, false
	}
	endpoint, err := url.JoinPath(region.PublicEndpoint, objectDeliveryPath)
	if err != nil {
		return messageUnreachable, false
	}
	body, err := json.Marshal(delivery)
	if err != nil {
		return messageUnreachable, false
	}
	ctx, cancel := context.WithTimeout(ctx, objectDeliveryTimeout)
	defer cancel()
	request, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(body))
	if err != nil {
		return messageUnreachable, false
	}
	at := strconv.FormatInt(time.Now().Unix(), 10)
	request.Header.Set("Content-Type", "application/json")
	request.Header.Set("X-Homeworldz-Delivery-Id", id)
	request.Header.Set("X-Homeworldz-Delivery-Time", at)
	request.Header.Set("X-Homeworldz-Delivery-Signature", signObjectDelivery(key, id, at, body))
	response, err := a.outfitHTTP.Do(request)
	if err != nil {
		var dial *net.OpError
		if errors.As(err, &dial) && dial.Op == "dial" {
			return messageUnreachable, false
		}
		return messageUnknown, false
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		a.logger.Warn("region refused an object delivery", "region", region.ID,
			"kind", delivery.Kind, "status", response.StatusCode)
		return messageUnreachable, false
	}
	var answer struct {
		Result *int `json:"result"`
		Held   bool `json:"held"`
	}
	if err := json.NewDecoder(io.LimitReader(response.Body, 4096)).Decode(&answer); err != nil || answer.Result == nil {
		return messageUnknown, false
	}
	return *answer.Result, answer.Held
}

const objectDeliveryPath = "/api/v1/object-deliveries"

// signObjectDelivery is checked by the region's ObjectDeliveryGuard, and both
// sides test the same example.
func signObjectDelivery(key []byte, id, at string, body []byte) string {
	mac := hmac.New(sha256.New, key)
	mac.Write([]byte(id + "\n" + at + "\n"))
	mac.Write(body)
	return hex.EncodeToString(mac.Sum(nil))
}

// noteVisit records an arrival. Best effort: a missed one leaves that
// person's objects unconfirmed there until they next arrive.
func (a *API) noteVisit(ctx context.Context, userID, regionID string) {
	if a.objectNames == nil {
		return
	}
	if err := a.objectNames.Visit(context.WithoutCancel(ctx), userID, regionID); err != nil {
		a.logger.Error("record region visit", "user", userID, "region", regionID, "error", err)
	}
}
