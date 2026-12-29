-- Accounts standing for people who made things a region archive brought here and
-- who have no account of their own. Each keeps the id the archive gave, so what
-- they made names them wherever it goes, and nobody can log in to one.
ALTER TABLE users ADD CONSTRAINT users_restored_no_login CHECK (
    kind <> 'restored' OR (
        password_hash IS NULL AND viewer_password_hash IS NULL AND
        email IS NULL AND verified_at IS NULL AND privileges = ''
    )
);

-- Residents of a grid that has closed, by the ids they had there. Loaded by the
-- operator, and trusted over what an archive says of the same id.
CREATE TABLE former_residents (
    id uuid PRIMARY KEY,
    name text NOT NULL CHECK (char_length(name) BETWEEN 1 AND 128),
    -- The name as it is compared: see restored.NameKey.
    name_key text NOT NULL CHECK (name_key <> ''),
    grid text NOT NULL CHECK (char_length(grid) BETWEEN 1 AND 32)
);

CREATE INDEX former_residents_name_key_idx ON former_residents (name_key);

-- What is known of each restored account and how. The name an archive claimed is
-- kept here, and only here while it is held back.
CREATE TABLE restored_creators (
    user_id uuid PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
    claimed_name text,
    name_key text,
    home_grid text,
    label text NOT NULL,
    -- Where the shown name came from, weakest first.
    name_source text NOT NULL
        CHECK (name_source IN ('none', 'archive', 'home-grid', 'residents', 'operator')),
    -- A name we know under another id, not shown until an operator approves it.
    held boolean NOT NULL DEFAULT false,
    first_archive text NOT NULL,
    created_at timestamptz NOT NULL DEFAULT now()
);

CREATE INDEX restored_creators_name_key_idx ON restored_creators (name_key);

INSERT INTO schema_metadata (version) VALUES (39);
