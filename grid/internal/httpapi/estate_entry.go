package httpapi

import (
	"context"

	"github.com/homeworldz/server/grid/internal/regions"
)

// mayEnter says whether a region's estate lets a user in. A region that enters
// people itself holds only the copy of its estate it was given at start, so
// everything that sends a user to a region asks here.
//
// An estate that cannot be read keeps nobody out: what cannot be read then is
// the database, and refusing would strand everyone rather than those banned.
func (a *API) mayEnter(ctx context.Context, userID, regionID string) bool {
	if a.estates == nil {
		return true
	}
	var owner string
	if a.provisioned != nil {
		provisioned, err := a.provisioned.Get(ctx, regionID)
		if err != nil {
			return true // not a provisioned region, so it has no estate
		}
		owner = provisioned.OwnerUserID
	}
	if owner != "" && owner == userID {
		return true
	}
	est, err := a.estates.ForRegion(ctx, regionID, owner)
	if err != nil {
		if a.logger != nil {
			a.logger.Error("read who an estate admits", "regionId", regionID, "error", err)
		}
		return true
	}
	return est.Admits(userID)
}

// enterableRegions is the regions a user may enter, so that a login passes over
// the rest as it does those offline.
type enterableRegions struct {
	regions.Store
	api    *API
	userID string
}

func (e enterableRegions) List(ctx context.Context) ([]regions.Region, error) {
	items, err := e.Store.List(ctx)
	if err != nil {
		return nil, err
	}
	open := make([]regions.Region, 0, len(items))
	for _, item := range items {
		if e.api.mayEnter(ctx, e.userID, item.ID) {
			open = append(open, item)
		}
	}
	return open, nil
}

func (e enterableRegions) Get(ctx context.Context, id string) (regions.Region, error) {
	item, err := e.Store.Get(ctx, id)
	if err == nil && !e.api.mayEnter(ctx, e.userID, item.ID) {
		return regions.Region{}, regions.ErrNotFound
	}
	return item, err
}
