# ADR 0041: Object Messaging and Names

Status: Accepted

This ADR records **current expectation and intent**, not a commitment, and is
expected to be revised as evidence arrives.

**Implementation state (2026-12-28).** Steps 1 to 3 are built: region and grid
scope, owner-only names, and scripts restored in the middle of a call. Besides
the unit tests, `tools/testclient/run-local.sh messages` sends between two
running regions and follows a name across their border. Nearby scope answers
`HW_ERR_UNREACHABLE`.

It adapts a 2013 InWorldz proposal, restated in
[SCRIPTER-HEAVEN.md](../SCRIPTER-HEAVEN.md). Halcyon never implemented that
proposal, so no content depends on its names or signatures, and this ADR changes
both where there is reason to. [SCRIPT-COMMS.md](../SCRIPT-COMMS.md) describes
the result for scripters.

## The problem

A script has no good way to reach a script in another object. Chat needs a
channel, a listener, and a filter against everyone else on that channel; it
stops at the region's edge; and it never says whether anyone heard. The usual
way out is a web server the scripter runs outside the grid.

Keys do not solve it alone. An object gets a new key each time it is rezzed, so
a script that remembers a key soon holds a dead one. What is missing is a name
that lasts, and a send that says what became of the message.

## Decision

### Prefix

Functions and constants that are Homeworldz's own start with `hw` and `HW_`.
[SCRIPTING.md](../SCRIPTING.md) requires a separate namespace for such
additions, and this is the first use of it. The proposal's `iw` prefix is not
kept: here `iw` means "as InWorldz did it", and InWorldz never did this.

### Interface

```lsl
integer HW_SCOPE_GRID   = 0;   // the whole grid
integer HW_SCOPE_NEARBY = 1;   // this region and those bordering it
integer HW_SCOPE_REGION = 2;   // this region only
integer HW_OWNER_ONLY   = 0x100;  // added to a scope when registering

integer hwRegisterName(string name, integer scope);
integer hwDeregisterName(string name, integer scope);
key     hwGetRegistrationKey(key owner, string name, integer scope);

integer hwMessageName(key owner, string name, integer scope, string message);
integer hwMessageObject(key object, string message);
integer hwMessageRemoteObject(key region, key object, key script, string message);

object_message(key region, key object, key script, key owner, string message)
```

`hwMessageName` is the one most scripts need. It finds the holder of a name and
delivers to that script in one step. `HW_SCOPE_GRID` is the scope most scripts
need, and is zero for that reason.

`hwMessageObject` reaches every script in a prim in the same region that has an
`object_message` handler. `hwMessageRemoteObject` reaches a prim in a named
region and exists mainly for replies. A `NULL_KEY` region means this one; a
`NULL_KEY` script means every script in the prim.

`object_message` is a new event. Its first four values describe the sender, and
the first three are what `hwMessageRemoteObject` takes, so a receiver can answer
without a lookup.

Everything but `hwGetRegistrationKey` returns one of these:

| Constant | Value | Meaning |
| --- | --- | --- |
| `HW_OK` | 0 | Registered, removed, or queued for at least one script |
| `HW_ERR_NOT_FOUND` | -1 | No such name, prim or script, or none there handles `object_message` |
| `HW_ERR_BUSY` | -2 | Every script that could take it has a full event queue |
| `HW_ERR_INVALID` | -3 | A bad scope or name, or a message that is too long |
| `HW_ERR_LIMIT` | -4 | Too many messages or names |
| `HW_ERR_IN_USE` | -5 | Another of the owner's objects, in another region, holds the name |
| `HW_ERR_UNREACHABLE` | -6 | The destination region is offline, or the grid cannot be reached |
| `HW_ERR_UNKNOWN` | -7 | No answer came back; the message may or may not have arrived |

`HW_OK` on a send means queued, not handled. A script that changes state drops
its queued events, these included. A sender that must know asks for a reply.

A message is delivered at most once. Nothing resends after a lost answer, and
nothing is stored for a destination that is offline.

### Names

- A name is 1 to 63 bytes, case-sensitive, and belongs to the object's owner.
  Two owners may use the same name.
- It leads to one script: one on the grid for grid scope, and one in each region
  for the others. Registering a name the owner already holds in that region and
  scope moves it to the caller. Grid scope across regions is stricter; see
  [Taking a name over](#taking-a-name-over).
- The scopes are independent, and a send uses the scope the name was registered
  in. The proposal had a grid registration remove every region one of the same
  name; here neither touches the other.
- A name survives a state change, a region restart and a border crossing. After
  a crossing, a region- or nearby-scope name belongs to the new region, unless
  the owner already has a holder of it there, which keeps it.
- A name ends when the script deregisters it, resets or is removed, and when the
  object is deleted, taken or changes owner.
- Rezzing from inventory does not bring names back, even though script state
  comes back. Otherwise rezzing a second copy would silently take the name from
  the first. Scripts register in `state_entry` and `on_rez`.

Keeping a name across a crossing departs from the proposal, which dropped it and
made the script register again. Script state already travels with the object, and
dropping the name would leave a gap on every crossing for each script to handle.

### Scopes

The object a message is for may be anywhere, and a scripter should not have to
know where. Grid scope is therefore the ordinary choice, and it costs nothing
extra when both objects are in one region: a region knows the names held in it,
looks there first, and asks the grid only when the name is not there.

The narrower scopes are for when *which* object matters. The same product can
stand in several regions under one name, and a button beside each should reach
its own. `HW_SCOPE_REGION` also needs no grid at all, so it works while the grid
is out of reach.

`HW_SCOPE_NEARBY` is for things that span a few regions. A send goes to the
holder in the sender's own region if there is one. If not, it goes to the holder
in each bordering region, all of them, since choosing one would be arbitrary.
It answers `HW_OK` if any took it. Bordering regions are the ones the grid
already lists as neighbors: those sharing an edge, and not a corner alone.

### Owner-only names

A script that registers with `HW_OWNER_ONLY` added to the scope receives
messages only from objects with the same owner. Anyone else is answered
`HW_ERR_NOT_FOUND`, and `hwGetRegistrationKey` tells them `NULL_KEY`, so they do
not learn that the name exists.

It holds for the whole script while it has any such name, and for messages sent
by key as well, or `hwMessageObject` would be a way round it. A script that also
has to hear from strangers needs a second script beside it.

Between regions this rests on the grid confirming the sender's owner, described
below. The owner's own object is refused where the grid cannot confirm it, so a
script that must hear from such objects leaves the flag off and checks a secret
instead.

A script can check the owner for itself. What it cannot do is stop strangers
from filling its event queue, which this does.

### What a lookup tells

`hwGetRegistrationKey` answers with the prim's key or `NULL_KEY`, and never with
the region. Anyone may look up anyone's names, and a worn object's region is its
wearer's location, which that person may be hiding. The proposal returned the
region because its senders had to supply it; `hwMessageName` removes the need.

Sending does reveal the sender's region to the receiver, as a reply needs it.
That is the sending script's choice.

## Between regions

### Whose word counts

Within a region, Falcon supplies the owner of the object a script runs in, and
no script can change it. Between regions that is no longer enough. Regions are
not trusted ([ADR 0028](0028-untrusted-region-trust-model.md)): whoever runs one
can alter its software and name any owner they like, and the grid keeps no
record of who owns a rezzed object to check that against. A hostile region could
otherwise take a creator's "Update Server" name and receive its messages, or
send that server commands as if from its creator.

So registering and sending are open to every object in every region, and the
grid says whether it can **confirm** the sender's owner. Where it can,
`object_message` carries the owner. Where it cannot, the owner is `NULL_KEY`,
which does not mean the object has none. What to do about that is the receiving
script's decision. A survey collector may take messages from anyone and never
look. Another script may ignore what is not confirmed, or accept a secret in
place of an owner. The region key is always true. The object and script keys are
the sending region's claim. Messages within a region always carry the owner.

The grid takes part in every login, teleport and border crossing, so it knows
where people have been, and an object is normally in a region because its owner
went there and rezzed it. It confirms an object's owner in a region where any of
these holds:

- the owner has been in that region; or
- the owner owns that region; or
- the object holds a grid- or nearby-scope name that was registered where its
  owner was confirmed, and that the grid itself has moved with it since.

The last is for trains and other things that travel by themselves. One that
registers a name at home stays confirmed wherever it goes. A further name it
registers on the way is not itself recorded as confirmed, or a region it passed
through could go on making confirmed names for its owner. One that holds no
name still works everywhere, but arrives as `NULL_KEY` from regions its owner
has never seen.

Visits are kept in a table of their own, one row for each person and region,
rather than read from the event log, which is a record for operators and may be
pruned. A visit counts on arrival; the log notes a teleport when it is prepared,
whether or not it completes. The table starts from what the log already holds,
accepting that difference. A region's rows are removed
when the region changes owner, since people trusted the place under someone
else, and names in it stop counting as confirmed.

Groups are not built yet. How a group-owned object is confirmed is decided with
them.

### What this does not prevent

A hostile region that someone *has* visited can send messages as that person,
and can register a name of theirs that is not in use. One they have not visited
can do the second, though what it then sends is not confirmed. This is accepted.
The alternative is to ask people to approve regions one at a time, and the
purpose here is that objects can talk across regions without anyone's leave. A
script guarding something valuable can sign its messages with `llHMAC` and a
secret, which holds as long as no copy of it runs in a region whose operator is
not trusted with that secret.

Logins are the grid's own knowledge. Teleports and crossings are reported by
regions holding the shared service token, so a region with that token could
invent a visit. That is harmless while one operator runs every region, and must
be closed, by replacing the token as ADR 0028 intends, before others join.

### Taking a name over

Were a grid-scope name simply to follow the latest registration, a region
someone once visited could take their working server's name at any time. So while
a holder in another region is reachable, a new registration is refused with
`HW_ERR_IN_USE`. Moving a server means taking up the old one first.

There are three exceptions:

- a region its owner owns can always take the name;
- an object whose owner is confirmed can take it from one registered where the
  owner was not, so that a stranger's region cannot sit on a name; and
- a name can be taken once the region holding it has been offline for a day, or
  has been removed from the grid.

The grid tells the region that lost the name, so that it stops delivering there.

### Knowing which region is calling

The shared service token does not say which region is calling, so these calls do
not use it. They go under the region runtime path, which already authenticates a
region by its own access key
([ADR 0024](0024-provisioned-region-identity.md)):

- `/api/v1/region-runtime/{region}/object-names`
- `/api/v1/region-runtime/{region}/object-messages`

The grid takes the region from that credential and never from the body.

The other direction needs the same care. A region holding the shared service
token could post straight to another region and pose as the grid. The grid
therefore signs each delivery with an HMAC keyed by the SHA-256 digest of the
destination's access key. The grid already stores that digest, the region can
compute it, and no other region has either. The signature covers a message id
and a time; the region refuses an old time or a repeated id.

This protects messages only. Every other internal route still trusts the shared
token, and replacing it stays the work ADR 0028 describes.

### The registry

One table holds the owner, name, scope, region, object, script and whether it is
owner-only. Region-scope names are not in it. Apart from a takeover, only the
region a name is in may change where it points:

- **Crossing.** Once the destination has activated the object, the source tells
  the grid where it went. The grid moves the name. The arriving region cannot
  claim a name for itself, since that would let any region take one.
- **Agreement.** After a restart, after names arrive or change, and every five
  minutes, the region sends the full set of names it holds. The grid removes
  that region's others and says which of the listed ones it has elsewhere or not
  at all, which the region then drops. Both leave alone a name that has been in
  its region for less than a minute, since word of it may still be on its way.
- **Offline.** The name stays, and sends to it answer `HW_ERR_UNREACHABLE`.

A message that arrives while its object is crossing finds nobody at the source.
The grid looks the name up again for up to two seconds before answering
`HW_ERR_NOT_FOUND`. This replaces the retry loop the proposal asked every
script to write.

### Waiting for the answer

A call that needs the grid suspends the calling script and nothing else, using
the runtime's existing host-call suspension. The region thread never waits. The
script's own events queue meanwhile, as in `llSleep`. After five seconds the
answer is `HW_ERR_UNKNOWN` for a send and `HW_ERR_UNREACHABLE` otherwise.

Script state captured during any other suspended call is refused on restore,
which restarts the script. An object that crossed while sending would then lose
its state, so a script restored in the middle of one of these calls goes on with
`HW_ERR_UNKNOWN` instead, or with `NULL_KEY` from a lookup.

## Limits

Starting values, to be revised from use:

| Limit | Value |
| --- | --- |
| Message | 1024 bytes; longer is refused, not cut |
| Names for one script | 16 |
| Grid- and nearby-scope names for one owner | 256 confirmed, and 256 not, so that a region the owner has never seen cannot use up their names |
| Calls through the grid for one object | 25 in 20 seconds, as for `llHTTPRequest` |

The message size follows from the 64-event queue. A full queue is then 64 KiB,
which fits beside a script's 128 KiB of variables in the 256 KiB state cap. At
4 KiB a full queue alone would reach the cap.

Messages delivered within a region, in any scope, have no rate limit beyond the
scheduler's budget and the receiver's queue, as with `llMessageLinked`.

## Order of work

1. **Region scope.** The functions, the event, owner-only names, and names saved
   with script state. This changes the saved state's version; the region must
   still read the current one, or every running script restarts at the upgrade.
   Proven by runtime tests covering each return value, a full queue, reset,
   restart, crossing, and a second copy rezzed from inventory.
2. **Suspended calls.** Restoring a script caught in the middle of one.
3. **Grid scope.** The visits and names tables, both routes and signed delivery.
   Proven by tests that an owner is confirmed only where this ADR says, and that
   a region cannot take a name in use elsewhere, move a name it does not hold,
   or forge or replay a delivery; then by a message between two live regions.
4. **Nearby scope.** The same routes, resolved over the neighbors.

Until then, nearby scope answers `HW_ERR_UNREACHABLE`.

## Not included

Local chat that carries across borders is about chat rather than addressed
messages, and needs its own decision. The proposal's `iwRegionShout` belongs
with it; nearby scope serves much of the same purpose.

## Alternatives considered

**Keep the proposal's lookup-then-send.** The lookup can be out of date by the
time of the send, so every careful script needs a retry loop, and the lookup has
to reveal the region.

**Deliver through `listen` or `link_message`.** Existing scripts would receive
messages they were not written for, and neither event has room for the sender's
region, script and owner.

**Answer sends by event.** This avoids suspending the script, but makes the
ordinary case — send, check, go on — into two handlers and a request key.

**Refuse grid names where the owner is not confirmed.** An earlier draft did. It
would have stopped a train registering in any region its owner had not visited.

**Pass on the owner any region names.** Simpler, but a script that checks the
owner, as most will, would be fooled by any region at all.

**Confirm only region owners, and people they list who accept.** An earlier
draft did. It is stricter, but most people own no region, so grid scope would
have been out of reach of most scripters until someone approved them.

**Let the operator mark whole regions as trusted.** The draft before that. It
leaves the operator to judge every region, and trusts a place where the question
is who runs it.

**Address a name by its region.** Safe with no rule at all, as the grid always
knows which region is which. But the sender must know where the receiver is and
be changed when it moves, which is the problem names are meant to solve.

**Pass the claimed owner with a flag saying whether it is confirmed.** A script
that forgets to check the flag is fooled, and nothing shows its author the
mistake. With `NULL_KEY`, the same careless script refuses.

**Region to region, without the grid.** Object crossings do this. It suits two
neighbors, but here each region would have to learn where every name is, and
judge a stranger's word on ownership.

## Relationship to other ADRs

- [ADR 0021](0021-script-runtime-boundary.md): suspension and saved state.
- [ADR 0024](0024-provisioned-region-identity.md): the region's credential.
- [ADR 0028](0028-untrusted-region-trust-model.md): why the grid must confirm
  owners.
- [ADR 0031](0031-lua-scripting-subset.md): Lua scripts would need these in
  their own `hw` namespace, beside `ll`.
- [ADR 0037](0037-object-border-crossings.md): object and script item ids are
  kept across a crossing, which is what lets a name follow.
