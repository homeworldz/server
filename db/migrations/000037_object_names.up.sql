-- Names scripts registered for the whole grid (hwRegisterName, ADR 0041). One
-- script holds each: a name belongs to an owner, and region_id is where its
-- holder stands now. confirmed says the owner was known to have been in the
-- region it was registered in, or to own it. placed_at is when the name last
-- came to that region, by registering there or moving there.
CREATE TABLE object_names (
    owner_id UUID NOT NULL,
    name TEXT NOT NULL CHECK (octet_length(name) BETWEEN 1 AND 63),
    region_id UUID NOT NULL,
    object_id UUID NOT NULL,
    script_id UUID NOT NULL,
    owner_only BOOLEAN NOT NULL,
    confirmed BOOLEAN NOT NULL,
    placed_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (owner_id, name)
);

CREATE INDEX object_names_region ON object_names (region_id, object_id);

-- The regions each person has been in, which is what lets the grid confirm
-- that an object there is theirs. Not read from event_log, which is a record
-- for operators and may be pruned. A region's rows go when it changes owner.
CREATE TABLE region_visits (
    user_id UUID NOT NULL,
    region_id UUID NOT NULL,
    first_visit_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (user_id, region_id)
);

CREATE INDEX region_visits_region ON region_visits (region_id);

-- What the log already holds. It notes a teleport when it is prepared, so a
-- few of these are visits that were never completed.
INSERT INTO region_visits (user_id, region_id, first_visit_at)
SELECT user_id, region_id, min(occurred_at) FROM event_log
WHERE kind IN ('login', 'teleport', 'crossing', 'transit')
  AND user_id IS NOT NULL AND region_id IS NOT NULL
GROUP BY user_id, region_id;

INSERT INTO schema_metadata (version) VALUES (37);
