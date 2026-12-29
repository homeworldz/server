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
	Ours     bool   // run by the grid's own people
}

type regionItem struct {
	ObjectID  string `json:"objectId"`
	ItemID    string `json:"itemId"`
	Name      string `json:"name"`
	AssetID   string `json:"assetId"`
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

// blanked counts what a region takes, or would take, out of a build.
type blanked struct {
	Prims     int `json:"prims"`
	Textures  int `json:"textures"`
	Shapes    int `json:"shapes"`
	Materials int `json:"materials"`
	Effects   int `json:"effects"`
	Inside    int `json:"inside"`
}

func (b blanked) any() bool { return b != blanked{} }

func (b blanked) String() string {
	var parts []string
	for _, count := range []struct {
		of        int
		one, many string
	}{{b.Prims, "part", "parts"}, {b.Textures, "texture", "textures"}, {b.Shapes, "shape", "shapes"},
		{b.Materials, "material", "materials"}, {b.Effects, "sound or particles", "sounds or particles"},
		{b.Inside, "thing inside", "things inside"}} {
		if count.of == 1 {
			parts = append(parts, "1 "+count.one)
		} else if count.of > 1 {
			parts = append(parts, fmt.Sprintf("%d %s", count.of, count.many))
		}
	}
	return strings.Join(parts, ", ")
}

// regionUses is where a creator's work is part of what others made.
type regionUses struct {
	Objects *[]struct {
		blanked
		ObjectID string   `json:"objectId"`
		Name     string   `json:"name"`
		OwnerID  string   `json:"ownerId"`
		Worn     bool     `json:"worn"`
		Position [3]int   `json:"position"`
		Shown    []string `json:"shown"`
	} `json:"objects"`
	Items []struct {
		regionItem
		OwnerID  string `json:"ownerId"`
		Inside   string `json:"inside"`
		Worn     bool   `json:"worn"`
		Position [3]int `json:"position"`
	} `json:"items"`
	Disputed []string `json:"disputed"`
}

// work says whose work a region is asked about, and what is known to be theirs.
type work struct {
	CreatorID string   `json:"creatorId"`
	Before    int64    `json:"before"`
	Assets    []string `json:"assets"`
	ObjectID  string   `json:"objectId,omitempty"`
	ItemID    string   `json:"itemId,omitempty"`
	AssetID   string   `json:"assetId,omitempty"`
	Prims     string   `json:"prims,omitempty"`
	Make      string   `json:"make,omitempty"`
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
