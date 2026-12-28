-- Friends. A friendship is two rows, one from each side, because what each
-- grants the other is their own to decide: rights_given is what user_id lets
-- friend_id do, in the viewer's bits (1 see when online, 2 see on the map,
-- 4 edit objects). Both rows are made and removed together.
CREATE TABLE friendships (
    user_id UUID NOT NULL,
    friend_id UUID NOT NULL,
    rights_given INTEGER NOT NULL DEFAULT 1,
    created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (user_id, friend_id)
);

-- An offer not yet accepted or declined. It is kept until it is answered, so
-- it reaches someone who was offline, and it is what an acceptance must name:
-- nobody becomes a friend of someone who did not ask. shown_at NULL marks one
-- its recipient's viewer has not been given.
CREATE TABLE friendship_offers (
    from_user_id UUID NOT NULL,
    to_user_id UUID NOT NULL,
    message TEXT NOT NULL,
    offered_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    shown_at TIMESTAMPTZ,
    PRIMARY KEY (from_user_id, to_user_id)
);

CREATE INDEX friendship_offers_to ON friendship_offers (to_user_id, offered_at);

INSERT INTO schema_metadata (version) VALUES (36);
