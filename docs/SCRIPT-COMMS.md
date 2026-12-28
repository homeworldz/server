# Script Communications

How LSL scripts in different objects send each other messages in Homeworldz, and
how they find each other by name.

**None of this works yet.** It describes the design in
[ADR 0041](adr/0041-object-messaging-and-names.md), so that it can be read and
tried on paper before it is built. Messages within a region come first, then
messages across the grid, then trusted users.

It grew out of a [2013 InWorldz proposal](SCRIPTER-HEAVEN.md) that was never
built there.

## The idea

A script gives itself a name. Another script sends a message to that name. The
message arrives as an event, and the sender is told whether it got there.

```lsl
// In one object
hwRegisterName("Danceball Rezzer", HW_SCOPE_REGION);

// In another object of the same owner
hwMessageName(llGetOwner(), "Danceball Rezzer", HW_SCOPE_REGION, "start");
```

There is no channel to choose, no chat range, and nobody else listening. The
name goes on working when the object is rezzed again and gets a new key, once
the new one has registered.

## At a glance

```lsl
integer hwRegisterName(string name, integer scope);
integer hwDeregisterName(string name, integer scope);
key     hwGetRegistrationKey(key owner, string name, integer scope);

integer hwMessageName(key owner, string name, integer scope, string message);
integer hwMessageObject(key object, string message);
integer hwMessageRemoteObject(key region, key object, key script, string message);

object_message(key region, key object, key script, key owner, string message)
```

| To do this | Use |
| --- | --- |
| Send to a script by its name | `hwMessageName` |
| Send to a prim in this region whose key you have | `hwMessageObject` |
| Answer a message | `hwMessageRemoteObject` |
| Talk to other prims in your own object | `llMessageLinked`, as always |

### Scopes

| Constant | Value | Where the name is known |
| --- | --- | --- |
| `HW_SCOPE_REGION` | 0 | In this region only |
| `HW_SCOPE_GRID` | 1 | Everywhere on the grid |

The two are separate. A script may hold a name in both, and changing one does
not touch the other.

### Results

Every function except `hwGetRegistrationKey` returns one of these. Zero is
success, and every failure is negative.

| Constant | Value | Meaning | What to do |
| --- | --- | --- | --- |
| `HW_OK` | 0 | Registered, removed, or on its way to at least one script | Carry on |
| `HW_ERR_NOT_FOUND` | -1 | No such name, prim or script, or none there has an `object_message` event | Check the name and owner; the object may not be rezzed |
| `HW_ERR_BUSY` | -2 | The receiver has too many events waiting | Wait, then try again |
| `HW_ERR_INVALID` | -3 | A bad scope or name, or a message that is too long | Fix the script |
| `HW_ERR_LIMIT` | -4 | Too many messages or names | Slow down |
| `HW_ERR_NOT_ALLOWED` | -5 | This object may not use a grid-wide name here | See [Who may register a grid-wide name](#who-may-register-a-grid-wide-name) |
| `HW_ERR_UNREACHABLE` | -6 | The other region is offline, or the grid cannot be reached | Try again later |
| `HW_ERR_UNKNOWN` | -7 | No answer came back; the message may or may not have arrived | Send again only if hearing it twice does no harm |

## Names

### hwRegisterName

```lsl
integer hwRegisterName(string name, integer scope)
```

Gives the calling script a name, 1 to 63 bytes long. Capitals matter:
`"Door"` and `"door"` are different names.

Names belong to the object's owner, so your "Door" and someone else's "Door" do
not collide. If you already have that name in that scope, on another object or
in another script, it moves to the script that registered last.

Register in both `state_entry` and `on_rez`:

```lsl
register()
{
    integer result = hwRegisterName("Danceball Rezzer", HW_SCOPE_REGION);
    if (result != HW_OK) llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }
}
```

`on_rez` is needed because a script taken into inventory carries on from where
it was when it is rezzed again. It does not go through `state_entry`, and its
names do not come back by themselves.

| The name is kept when | The name ends when |
| --- | --- |
| the script changes state | the script resets or is removed |
| the region restarts | the object is deleted or taken |
| the object crosses into another region | the object changes owner |
| | the script calls `hwDeregisterName` |

After a crossing, a region-scope name is known in the new region instead of the
old one. A grid-scope name follows the object, unless it may not be used in the
new region, in which case it ends.

### hwDeregisterName

```lsl
integer hwDeregisterName(string name, integer scope)
```

Gives up a name while the object stays where it is. Most scripts never need it.

### hwGetRegistrationKey

```lsl
key hwGetRegistrationKey(key owner, string name, integer scope)
```

Returns the key of the prim holding a name, or `NULL_KEY` if there is none. Use
it to check whether something is there, or to use the key with another function:

```lsl
key rezzer = hwGetRegistrationKey(llGetOwner(), "Danceball Rezzer", HW_SCOPE_REGION);
if (rezzer != NULL_KEY)
    llOwnerSay("The rezzer is at " +
        (string)llList2Vector(llGetObjectDetails(rezzer, [OBJECT_POS]), 0));
```

There is no need to call it before `hwMessageName`, which does its own lookup.

Anyone can look up anyone's names, so do not put anything private in one. The
answer never says which region the prim is in.

## Sending

### hwMessageName

```lsl
integer hwMessageName(key owner, string name, integer scope, string message)
```

Sends a message to the script holding a name. This is the one to reach for
first.

`owner` is whose name it is. That is usually `llGetOwner()`, for objects of the
same owner. In something you sell, it is `llGetCreator()`, to reach an object of
yours from one that now belongs to someone else.

### hwMessageObject

```lsl
integer hwMessageObject(key object, string message)
```

Sends to a prim in the same region by its key, however you came by it: a touch,
a sensor, a collision, or `llRezObject`'s `object_rez` event. Every script in the
prim with an `object_message` event receives it. No name is needed.

```lsl
default
{
    touch_start(integer count)
    {
        llRezObject("Danceball", llGetPos() + <0.0, 0.0, 2.0>, ZERO_VECTOR, ZERO_ROTATION, 0);
    }

    object_rez(key id)
    {
        if (hwMessageObject(id, "color|<1.0, 0.0, 0.0>") != HW_OK)
            llOwnerSay("The ball did not get its color.");
    }
}
```

### hwMessageRemoteObject

```lsl
integer hwMessageRemoteObject(key region, key object, key script, string message)
```

Sends to a prim in any region. Its main use is to answer a message, since
`object_message` supplies the first three values.

`NULL_KEY` for the region means this region. `NULL_KEY` for the script means
every script in the prim; naming the script is safer, since someone who can
modify the object could add a script of their own to listen.

## Receiving

### object_message

```lsl
object_message(key region, key object, key script, key owner, string message)
```

| Value | What it is |
| --- | --- |
| `region` | The region the message came from |
| `object` | The prim that sent it |
| `script` | The script that sent it |
| `owner` | The owner of the object that sent it, or `NULL_KEY` if the grid cannot confirm who that is |
| `message` | The text |

**Anyone can send to your script.** Names can be looked up by anybody, so check
`owner` before doing what a message says:

```lsl
object_message(key region, key object, key script, key owner, string message)
{
    if (owner != llGetOwner()) return;
    // safe to obey
}
```

### When the owner is `NULL_KEY`

Every object has an owner. `NULL_KEY` means the grid cannot confirm who it is.

It never happens between objects in the same region. Between regions, the owner
comes from the region the message was sent from, and anyone may run a region, so
the grid does not simply take its word. It confirms the owner when that person
owns the region the message came from. Later, it will also confirm people that
region's owner has listed as trusted, once they have agreed to it.

The check above needs nothing extra to handle this, as `NULL_KEY` is never equal
to an owner. A script that serves strangers should expect `NULL_KEY` often:
most customers are on land in a region they do not own.

A sender can put its owner's key in the message. Treat that as what the sender
says, not as something known.

## Example: a remote control

A button that starts and stops a rezzer elsewhere in the region.

The rezzer:

```lsl
register()
{
    integer result = hwRegisterName("Danceball Rezzer", HW_SCOPE_REGION);
    if (result != HW_OK) llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }

    object_message(key region, key object, key script, key owner, string message)
    {
        if (owner != llGetOwner()) return;
        if (message == "start") llSetTimerEvent(5.0);
        else if (message == "stop") llSetTimerEvent(0.0);
    }

    timer()
    {
        llRezObject("Danceball", llGetPos() + <0.0, 0.0, 2.0>, ZERO_VECTOR, ZERO_ROTATION, 0);
    }
}
```

The button:

```lsl
integer running;

default
{
    touch_start(integer count)
    {
        if (llDetectedKey(0) != llGetOwner()) return;

        string command = "start";
        if (running) command = "stop";

        integer result = hwMessageName(llGetOwner(), "Danceball Rezzer",
                                       HW_SCOPE_REGION, command);
        if (result == HW_OK) running = !running;
        else if (result == HW_ERR_NOT_FOUND) llOwnerSay("There is no rezzer in this region.");
        else llOwnerSay("The rezzer did not get that: " + (string)result);
    }
}
```

## Example: an update server

A product that asks its creator's server, anywhere on the grid, whether there is
a newer version. The server must be in a region its owner owns (see
[below](#who-may-register-a-grid-wide-name)); the product can be anywhere.

The server:

```lsl
string  gName = "Update Server";
integer gLatest = 12;

register()
{
    integer result = hwRegisterName(gName, HW_SCOPE_GRID);
    if (result == HW_ERR_NOT_ALLOWED)
        llOwnerSay("Grid-wide names cannot be used here.");
    else if (result != HW_OK)
        llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }

    object_message(key region, key object, key script, key owner, string message)
    {
        // The owner is not checked: this tells strangers nothing private.
        if (message == "version?")
            hwMessageRemoteObject(region, object, script, "version|" + (string)gLatest);
    }
}
```

The product:

```lsl
integer gVersion = 11;

default
{
    on_rez(integer start)
    {
        integer result = hwMessageName(llGetCreator(), "Update Server",
                                       HW_SCOPE_GRID, "version?");
        if (result != HW_OK) llOwnerSay("Could not check for updates.");
    }

    object_message(key region, key object, key script, key owner, string message)
    {
        // Only the creator's server may answer.
        if (owner != llGetCreator()) return;

        list parts = llParseString2List(message, ["|"], []);
        if (llList2String(parts, 0) == "version" && llList2Integer(parts, 1) > gVersion)
            llOwnerSay("A newer version is available.");
    }
}
```

The two checks differ for a reason. The server answers anyone, because its
answer is harmless. The product listens to one person, because a false answer
could mislead its owner. The server's owner is confirmed, as only a confirmed
owner can hold a grid-wide name.

## Example: matching answers to questions

`HW_OK` means the message is waiting for the other script, not that the script
has dealt with it. When you need to know, ask for an answer, and number the
questions so that a late answer is not mistaken for the current one.

```lsl
integer gRequest;

ask(string question)
{
    ++gRequest;
    integer result = hwMessageName(llGetOwner(), "Scoreboard", HW_SCOPE_REGION,
                                   (string)gRequest + "|" + question);
    if (result == HW_OK) llSetTimerEvent(10.0);
    else llOwnerSay("The scoreboard cannot be reached: " + (string)result);
}

default
{
    touch_start(integer count) { ask("score?"); }

    object_message(key region, key object, key script, key owner, string message)
    {
        if (owner != llGetOwner()) return;
        list parts = llParseString2List(message, ["|"], []);
        if (llList2Integer(parts, 0) != gRequest) return;
        llSetTimerEvent(0.0);
        llSay(0, "The score is " + llList2String(parts, 1));
    }

    timer()
    {
        llSetTimerEvent(0.0);
        llOwnerSay("The scoreboard did not answer.");
    }
}
```

The scoreboard sends the number back with its answer:

```lsl
integer gScore;

register()
{
    integer result = hwRegisterName("Scoreboard", HW_SCOPE_REGION);
    if (result != HW_OK) llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }

    object_message(key region, key object, key script, key owner, string message)
    {
        if (owner != llGetOwner()) return;
        list parts = llParseString2List(message, ["|"], []);
        if (llList2String(parts, 1) == "score?")
            hwMessageRemoteObject(region, object, script,
                                  llList2String(parts, 0) + "|" + (string)gScore);
    }
}
```

## Example: trying again

There is no need to look a name up again when a send fails: that happens on
every send, and an object that is crossing a border is waited for. What is left
is a receiver that is busy or a region that is offline.

```lsl
// Sends to one of the owner's grid-wide names, trying up to five times.
integer send(string name, string message)
{
    integer result;
    integer attempt;
    for (attempt = 0; attempt < 5; ++attempt)
    {
        if (attempt) llSleep(5.0);
        result = hwMessageName(llGetOwner(), name, HW_SCOPE_GRID, message);
        if (result != HW_ERR_BUSY && result != HW_ERR_UNREACHABLE) return result;
    }
    return result;
}
```

`HW_ERR_UNKNOWN` is left out on purpose, because the message may have arrived.
Trying again is fine for "the door is open", but not for "add 10 points".

A message is never delivered twice by itself, and never kept for later. If the
receiver is not there, it is gone.

## Who may register a grid-wide name

A grid-wide name needs an owner the grid can confirm:

- **At first**, the object must be in a region its owner owns.
- **Later**, a region's owner will be able to list trusted users, such as
  tenants. Each must accept, signed in to the grid as themselves. Only accept
  for someone you trust: whoever runs that region would be able to send messages
  as you.

Anywhere else, `hwRegisterName` returns `HW_ERR_NOT_ALLOWED` for
`HW_SCOPE_GRID`. Objects owned by a group cannot hold grid-wide names.

Anyone can **send** to a grid-wide name from anywhere, and anyone can use
region-scope names in any region where their scripts run.

## Limits

These are starting values and may change.

| Limit | Value |
| --- | --- |
| Message | 1024 bytes; a longer one is refused, not cut |
| Names for one script | 16 |
| Grid-wide names for one owner | 256 |
| Grid-wide calls for one object | 25 in 20 seconds |

## Worth knowing

- **Grid-wide calls can wait.** The script stops until the grid answers, for up
  to about five seconds, and its other events wait as they do during `llSleep`.
  The rest of the region is not held up. Calls within a region do not wait.
- **Changing state drops waiting messages**, as it drops every waiting event.
- **Sending shows where you are.** The receiver is told the sender's region. For
  something worn, that is where its wearer is.
