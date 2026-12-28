# ADR 0041: Object Messaging and Names

Status: Accepted

This ADR records **current expectation and intent**, not a commitment, and is
expected to be revised as evidence arrives. Nothing in it is built.

It adapts a 2013 InWorldz proposal, restated in
[SCRIPTER-HEAVEN.md](../SCRIPTER-HEAVEN.md). Halcyon never implemented that
proposal, so no content depends on its names or signatures, and this ADR changes
both where there is reason to. [SCRIPT-COMMS.md](../SCRIPT-COMMS.md) describes the
result for scripters.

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
integer HW_SCOPE_REGION = 0;   // this region
integer HW_SCOPE_GRID   = 1;   // the whole grid

integer hwRegisterName(string name, integer scope);
integer hwDeregisterName(string name, integer scope);
key     hwGetRegistrationKey(key owner, string name, integer scope);

integer hwMessageName(key owner, string name, integer scope, string message);
integer hwMessageObject(key object, string message);
integer hwMessageRemoteObject(key region, key object, key script, string message);

object_message(key region, key object, key script, key owner, string message)
```

`hwMessageName` is the one most scripts need. It finds the holder of a name and
delivers to that script in one step.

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
| `HW_ERR_NOT_ALLOWED` | -5 | Grid scope is not open to this object here |
| `HW_ERR_UNREACHABLE` | -6 | The destination region is offline, or the grid cannot be reached |
| `HW_ERR_UNKNOWN` | -7 | No answer came back; the message may or may not have arrived |

`HW_OK` on a send means queued, not handled. A script that changes state drops
its queued events, these included. A sender that must know asks for a reply.

A message is delivered at most once. Nothing resends after a lost answer, and
nothing is stored for a destination that is offline.

### Names

- A name is 1 to 63 bytes, case-sensitive, and belongs to the object's owner.
  Two owners may use the same name.
- It leads to one script. Registering a name the owner already holds in that
  scope moves it to the caller.
- The scopes are independent. The proposal had a grid registration remove every
  region one of the same name; here neither touches the other.
- A name survives a state change, a region restart and a border crossing. After
  a crossing, a region-scope name belongs to the new region.
- A name ends when the script deregisters it, resets or is removed, and when the
  object is deleted, taken or changes owner.
- Rezzing from inventory does not bring names back, even though script state
  comes back. Otherwise rezzing a second copy would silently take the name from
  the first. Scripts register in `state_entry` and `on_rez`.

Keeping a name across a crossing departs from the proposal, which dropped it and
made the script register again. Script state already travels with the object, and
dropping the name would leave a gap on every crossing for each script to handle.

### What a lookup tells

`hwGetRegistrationKey` answers with the prim's key or `NULL_KEY`, and never with
the region. Anyone may look up anyone's names, and a worn object's region is its
wearer's location, which that person may be hiding. The proposal returned the
region because its senders had to supply it; `hwMessageName` removes the need.

Sending does reveal the sender's region to the receiver, as a reply needs it.
That is the sending script's choice.

## Grid scope

### Whose word counts

Within a region, Falcon supplies the owner of the object a script runs in, and
no script can change it. Between regions that is no longer enough. Regions are
not trusted ([ADR 0028](0028-untrusted-region-trust-model.md)): whoever runs one
can alter its software and name any owner they like, and the grid keeps no
record of who owns a rezzed object to check that against. A hostile region could
otherwise take a creator's "Update Server" name and receive its messages, or
send that server commands as if from its creator.

So trust rests on people, not on regions. The grid **confirms** an object's
owner where one of these holds:

- the owner is the owner of the region, by the grid's own record of it; or
- the owner is on that region's list of trusted users, and has agreed to be.

The first is sound because the access key proves which region is calling: a
region that lies about its own owner's objects harms only its own operator. A
region with no owner on record confirms nobody by it.

A grid-scope name may be registered only by an object whose owner is confirmed.
Anywhere else the answer is `HW_ERR_NOT_ALLOWED`. Region scope has no such rule:
a region is already the authority on itself.

Sending is open to every object, so that a sold object can still reach its
creator's server from anywhere. Where the owner is not confirmed,
`object_message` arrives with `NULL_KEY` as the owner. That does not mean the
object has no owner, only that the grid cannot say who it is. The object and
script keys are then the region's claim as well; the region key is always true.
Messages within a region always carry the owner. A sender may still name its
owner in the message text, where it is plainly a claim.

Group-owned objects are never confirmed, as a region's owner and its trusted
users are people.

### Trusted users

A region's owner may list other users as trusted there, so that a tenant, say,
can run a server under a grid-wide name. The listing does nothing until that
user accepts it, signed in to the grid as themselves and not through the region.
Acceptance is the part that matters: being listed lets the region's operator
speak as that user, so an owner who could list people alone could list, and then
impersonate, anyone.

Either side may end it at any time. The user's grid-scope names in that region
are removed with it, as they are when the region changes owner.

The list comes after the first version, which confirms region owners only. It
needs a place for users to accept, and adding it changes no script.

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

One table, keyed by owner and name, holds the region, object and script. Only
the region a name is in may change where it points:

- **Crossing.** Once the destination has activated the object, the source tells
  the grid where it went. The grid moves the name, or removes it if it cannot
  confirm the owner there. The arriving region cannot claim a name for itself,
  since that would let any region take one.
- **Restart.** The region sends the full set of names it restored, and the grid
  removes that region's others.
- **Offline.** The name stays, and sends to it answer `HW_ERR_UNREACHABLE`.

A message that arrives while its object is crossing finds nobody at the source.
The grid looks the name up again for up to two seconds before answering
`HW_ERR_NOT_FOUND`. This replaces the retry loop the proposal asked every
script to write.

### Waiting for the answer

A grid-scope call suspends the calling script and nothing else, using the
runtime's existing host-call suspension. The region thread never waits. The
script's own events queue meanwhile, as in `llSleep`. After five seconds the
answer is `HW_ERR_UNKNOWN` for a send and `HW_ERR_UNREACHABLE` otherwise.

Two gaps need closing first. No region function uses that suspension yet, so
this would be its first real use. And script state captured during such a call is
refused on restore, which restarts the script: an object that crossed while
sending would lose its state. A script restored in the middle of one of these
calls must instead go on with `HW_ERR_UNKNOWN`.

## Limits

Starting values, to be revised from use:

| Limit | Value |
| --- | --- |
| Message | 1024 bytes; longer is refused, not cut |
| Names for one script | 16 |
| Grid-scope names for one owner | 256 |
| Grid-scope calls for one object | 25 in 20 seconds, as for `llHTTPRequest` |

The message size follows from the 64-event queue. A full queue is then 64 KiB,
which fits beside a script's 128 KiB of variables in the 256 KiB state cap. At
4 KiB a full queue alone would reach the cap.

Messages within a region have no rate limit beyond the scheduler's budget and
the receiver's queue, as with `llMessageLinked`.

## Order of work

1. **Region scope.** The functions, the event, and names saved with script
   state. This changes the saved state's version; the region must still read the
   current one, or every running script restarts at the upgrade. Proven by
   runtime tests covering each return value, a full queue, reset, restart,
   crossing, and a second copy rezzed from inventory.
2. **Suspended calls.** Restoring a script caught in the middle of one.
3. **Grid scope, for region owners.** The table, both routes and signed
   delivery. Proven by tests that a region cannot register for an owner the grid
   does not confirm, take another region's name, or forge or replay a delivery;
   then by a message between two live regions.
4. **Trusted users.** The list, and a way for users to accept and withdraw.

Until step 3, grid scope answers `HW_ERR_NOT_ALLOWED`.

## Not included

The proposal's `iwRegionShout`, and local chat that carries across borders, are
about chat rather than addressed messages. They share nothing with this design
and need their own decision.

## Alternatives considered

**Keep the proposal's lookup-then-send.** The lookup can be out of date by the
time of the send, so every careful script needs a retry loop, and the lookup has
to reveal the region.

**Deliver through `listen` or `link_message`.** Existing scripts would receive
messages they were not written for, and neither event has room for the sender's
region, script and owner.

**Answer sends by event.** This avoids suspending the script, but makes the
ordinary case — send, check, go on — into two handlers and a request key.

**Let any region register grid names and warn scripters.** The person harmed is
the creator whose name was taken, who never sees the warning.

**Let the operator mark whole regions as trusted.** An earlier draft did. It
trusts a place where the question is who runs it, and leaves the operator to
judge every region. The people whose names are at stake decide instead.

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
