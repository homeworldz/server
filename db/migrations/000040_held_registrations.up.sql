-- The addresses a closed grid had for its residents. Used only to ask one of
-- them whether they are the person registering under their name. They are not
-- contact addresses: they are old, never confirmed here, never copied to an
-- account, and never given to a region.
CREATE TABLE former_resident_emails (
    resident_id uuid PRIMARY KEY REFERENCES former_residents(id) ON DELETE CASCADE,
    email text NOT NULL CHECK (char_length(email) BETWEEN 3 AND 254)
);

-- Registrations under the name of a former resident, kept from being finished
-- until it is known whether this is them. Released by the code sent to the old
-- address, or by an operator.
CREATE TABLE held_registrations (
    user_id uuid PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
    resident_id uuid NOT NULL REFERENCES former_residents(id) ON DELETE CASCADE,
    -- SHA-256 of the code sent to the old address; null where there is none.
    code_hash bytea CHECK (octet_length(code_hash) = 32),
    created_at timestamptz NOT NULL DEFAULT now()
);

INSERT INTO schema_metadata (version) VALUES (40);
