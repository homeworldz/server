DELETE FROM object_names WHERE scope <> 0;

DROP INDEX object_names_grid;

ALTER TABLE object_names DROP CONSTRAINT object_names_pkey;

ALTER TABLE object_names DROP COLUMN scope;

ALTER TABLE object_names ADD PRIMARY KEY (owner_id, name);

DELETE FROM schema_metadata WHERE version = 38;
