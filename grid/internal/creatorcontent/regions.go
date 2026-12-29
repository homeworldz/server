// Package creatorcontent finds what somebody made, in every region and
// inventory, and removes it when they ask. docs/ARCHIVES.md is the guide.
package creatorcontent

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"strings"
	"time"
)

// Region is one that may hold something of theirs.
type Region struct {
	ID       string
	Name     string
	OwnerID  string
	Endpoint string // empty when it is not running
}

type regionItem struct {
	ObjectID  string `json:"objectId"`
	ItemID    string `json:"itemId"`
	Name      string `json:"name"`
	AssetType int    `json:"assetType"`
	Created   int64  `json:"created"`
}

type regionObject struct {
	ObjectID   string       `json:"objectId"`
	Name       string       `json:"name"`
	OwnerID    string       `json:"ownerId"`
	CreatorID  string       `json:"creatorId"`
	Worn       bool         `json:"worn"`
	Parts      int          `json:"parts"`
	TheirParts int          `json:"theirParts"`
	Created    int64        `json:"created"`
	Position   [3]int       `json:"position"`
	Items      []regionItem `json:"items"`
}

// regionCopy is a thing in a region as the inventory item made of it.
type regionCopy struct {
	AssetID             string `json:"assetId"`
	CreatorID           string `json:"creatorId"`
	OwnerID             string `json:"ownerId"`
	Name                string `json:"name"`
	Description         string `json:"description"`
	AssetType           int    `json:"assetType"`
	InventoryType       int    `json:"inventoryType"`
	Flags               uint32 `json:"flags"`
	BasePermissions     uint32 `json:"basePermissions"`
	CurrentPermissions  uint32 `json:"currentPermissions"`
	EveryonePermissions uint32 `json:"everyonePermissions"`
	NextPermissions     uint32 `json:"nextPermissions"`
	Created             int64  `json:"created"`
}

// regionCaller asks running regions, as the grid does.
type regionCaller struct {
	token  string
	client *http.Client
}

func newRegionCaller(token string) regionCaller {
	// A copy of a large object waits for everything in it to be stored.
	return regionCaller{token: token, client: &http.Client{Timeout: 2 * time.Minute}}
}

func (c regionCaller) call(ctx context.Context, region Region, method, action string, body, answer any) error {
	endpoint, err := url.JoinPath(region.Endpoint, "api", "v1", "creator-content", action)
	if err != nil {
		return err
	}
	var content io.Reader
	if body != nil {
		encoded, err := json.Marshal(body)
		if err != nil {
			return err
		}
		content = bytes.NewReader(encoded)
	}
	request, err := http.NewRequestWithContext(ctx, method, endpoint, content)
	if err != nil {
		return err
	}
	request.Header.Set("Authorization", "Bearer "+c.token)
	request.Header.Set("Content-Type", "application/json")
	response, err := c.client.Do(request)
	if err != nil {
		return err
	}
	defer response.Body.Close()
	const limit = 64 << 20
	reply, err := io.ReadAll(io.LimitReader(response.Body, limit))
	if err != nil {
		return err
	}
	if response.StatusCode/100 != 2 {
		var refusal struct {
			Message string `json:"message"`
		}
		_ = json.Unmarshal(reply, &refusal)
		if refusal.Message == "" {
			refusal.Message = "it is too old a version, or does not answer"
		}
		return fmt.Errorf("%s (%d)", strings.TrimSpace(refusal.Message), response.StatusCode)
	}
	if answer == nil {
		return nil
	}
	if err := json.Unmarshal(reply, answer); err != nil {
		return errors.New("its answer cannot be read")
	}
	return nil
}
