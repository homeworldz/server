DROP TABLE restored_creators;

DROP TABLE former_residents;

ALTER TABLE users DROP CONSTRAINT users_restored_no_login;

DELETE FROM schema_metadata WHERE version = 39;
