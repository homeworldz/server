-- What was removed because its creator asked, kept for 30 days in case it has
-- to be put back (docs/ARCHIVES.md). Like retained_inventory_items it is not
-- inventory, so no listing can show it. A thing from a region is kept as the
-- inventory item its owner would get back.
CREATE TABLE removed_content (
    id uuid PRIMARY KEY,
    -- Who asked. Not a foreign key: this outlives their account.
    requested_by uuid NOT NULL,
    owner_user_id uuid NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    creator_user_id uuid,
    -- Where it was: a folder of the owner's, or an object in a region.
    folder_id uuid,
    region_id uuid,
    object_id uuid,
    place text NOT NULL,
    asset_id uuid NOT NULL,
    asset_type smallint NOT NULL CHECK (asset_type BETWEEN 0 AND 127),
    inventory_type smallint NOT NULL CHECK (inventory_type BETWEEN 0 AND 127),
    name text NOT NULL CHECK (length(name) BETWEEN 1 AND 255),
    description text NOT NULL DEFAULT '' CHECK (length(description) <= 1024),
    flags bigint NOT NULL CHECK (flags BETWEEN 0 AND 4294967295),
    base_permissions bigint NOT NULL CHECK (base_permissions BETWEEN 0 AND 4294967295),
    current_permissions bigint NOT NULL CHECK (current_permissions BETWEEN 0 AND 4294967295),
    everyone_permissions bigint NOT NULL CHECK (everyone_permissions BETWEEN 0 AND 4294967295),
    next_permissions bigint NOT NULL CHECK (next_permissions BETWEEN 0 AND 4294967295),
    created_at timestamptz NOT NULL,
    removed_at timestamptz NOT NULL DEFAULT now()
);

CREATE INDEX removed_content_requested_by ON removed_content(requested_by, removed_at);

INSERT INTO schema_metadata (version) VALUES (41);
