-- Names registered for a region and those bordering it (HW_SCOPE_NEARBY, ADR
-- 0041) beside the grid-wide ones. scope is the HW_SCOPE_ value: 0 for the
-- grid, where an owner's name is held once, and 1 for nearby, where it is held
-- once in each region.
ALTER TABLE object_names ADD COLUMN scope INTEGER NOT NULL DEFAULT 0 CHECK (scope IN (0, 1));

ALTER TABLE object_names ALTER COLUMN scope DROP DEFAULT;

ALTER TABLE object_names DROP CONSTRAINT object_names_pkey;

ALTER TABLE object_names ADD PRIMARY KEY (owner_id, name, scope, region_id);

CREATE UNIQUE INDEX object_names_grid ON object_names (owner_id, name) WHERE scope = 0;

INSERT INTO schema_metadata (version) VALUES (38);
