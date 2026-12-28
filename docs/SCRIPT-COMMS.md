# Script Communications

How LSL scripts in different objects send each other messages in Homeworldz, and
how they find each other by name.

**So far only `HW_SCOPE_REGION` works.** A script can register a name, find one
and send to it within its own region, and `HW_OWNER_ONLY` works there too. Until
the wider scopes are built, `HW_SCOPE_GRID`, `HW_SCOPE_NEARBY` and messages to
another region answer `HW_ERR_UNREACHABLE`. The examples below use
`HW_SCOPE_GRID` where it is the right choice; to try them now, put
`HW_SCOPE_REGION` in its place. The design is
[ADR 0041](adr/0041-object-messaging-and-names.md).

It grew out of a [2013 InWorldz proposal](SCRIPTER-HEAVEN.md) that was never
built there.

## The idea

A script gives itself a name. Another script, anywhere on the grid, sends a
message to that name. The message arrives as an event, and the sender is told
whether it got there.

```lsl
// In one object
hwRegisterName("Danceball Rezzer", HW_SCOPE_GRID);

// In another object of the same owner, in any region
hwMessageName(llGetOwner(), "Danceball Rezzer", HW_SCOPE_GRID, "start");
```

There is no channel to choose, no chat range, no region to look up, and nobody
else listening. The name goes on working when the object is rezzed again and
gets a new key, once the new one has registered.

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
| `HW_SCOPE_GRID` | 0 | Everywhere on the grid |
| `HW_SCOPE_NEARBY` | 1 | In this region and the regions bordering it |
| `HW_SCOPE_REGION` | 2 | In this region only |

**Use `HW_SCOPE_GRID` unless you have a reason not to.** It works wherever the
two objects are. When they are in the same region the message goes straight
across, without going through the grid, so nothing is lost by it.

Use a narrower scope when you want the one *here*:

- `HW_SCOPE_REGION` lets the same object stand in several regions under the same
  name, each reached only from its own region. It also works while the grid
  cannot be reached.
- `HW_SCOPE_NEARBY` suits something that spans a few regions, such as a railway.
  A message goes to the holder in the sender's region if there is one. If not,
  it goes to the holder in **every** bordering region that has one. Regions that
  only touch at a corner do not count.

The scopes are separate, so send with the same scope the name was registered in.
A script may hold a name in more than one.

### Results

Every function except `hwGetRegistrationKey` returns one of these. Zero is
success, and every failure is negative.

| Constant | Value | Meaning | What to do |
| --- | --- | --- | --- |
| `HW_OK` | 0 | Registered, removed, or on its way to at least one script | Carry on |
| `HW_ERR_NOT_FOUND` | -1 | No such name, prim or script, none there has an `object_message` event, or it is [owner-only](#owner-only-names) and not yours | Check the name and owner; the object may not be rezzed |
| `HW_ERR_BUSY` | -2 | The receiver has too many events waiting | Wait, then try again |
| `HW_ERR_INVALID` | -3 | A bad scope or name, or a message that is too long | Fix the script |
| `HW_ERR_LIMIT` | -4 | Too many messages or names | Slow down |
| `HW_ERR_IN_USE` | -5 | Another of your objects, in another region, has the name | Take that one up first, or use another name |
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
not collide.

If you already have that name in that scope in the same region, it moves to the
script that registered last. A grid-wide name held in **another** region is not
taken over: the answer is `HW_ERR_IN_USE` until that object is taken up or its
region has been offline for a day. You can always take it in a region you own,
or from an object registered where the grid could not confirm you.

Register in both `state_entry` and `on_rez`:

```lsl
register()
{
    integer result = hwRegisterName("Danceball Rezzer", HW_SCOPE_GRID);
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

A grid-wide name follows the object everywhere. After a crossing, a region or
nearby name belongs to the new region instead of the old one, unless you already
have an object there holding it. In that case the one already there keeps it.

### Owner-only names

Add `HW_OWNER_ONLY` to the scope when registering, and the script hears only
from objects with the same owner as its own:

```lsl
hwRegisterName("Danceball Rezzer", HW_SCOPE_GRID | HW_OWNER_ONLY);
```

Senders do nothing different, and use the plain scope. Anyone else is told
`HW_ERR_NOT_FOUND`, so they do not learn the name is there.

This saves checking the owner yourself, and strangers cannot fill the script's
event queue with messages it would only throw away.

It covers everything sent to that script, by name or by key, for as long as it
holds any owner-only name. The script would not hear a stranger's *answer*
either, so talk to other people's objects from a second script.

Your own objects are refused too when the grid cannot confirm they are yours
(see [When the owner is `NULL_KEY`](#when-the-owner-is-null_key)). For things
that travel by themselves, leave the flag off and use an
[access key](#example-a-train-and-an-access-key).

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
it to check whether something is there, or to use the key with another function.
Most of those, `llGetObjectDetails` among them, only know objects in the same
region, so this is a use for region scope:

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

**Anyone can send to your script**, unless its name is
[owner-only](#owner-only-names). For some devices that is the whole point, and
there is nothing to check: see the [survey](#example-an-open-survey) below. Where
it does matter who is asking, check `owner` before doing what a message says:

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
the grid does not simply take its word. It confirms the owner if:

- that person has ever been in that region, or owns it; or
- the object holds a grid-wide or nearby name that it registered somewhere the
  owner was confirmed, and has traveled from there.

Most objects are where they are because their owner went there and rezzed them,
so this covers most messages. The usual exception is something that travels by
itself, such as a train, into regions its owner has never seen. Give it a
grid-wide name before it sets off, and it stays confirmed all the way.

**The message still arrives.** What to do with it is up to your script:

- ignore it, which the owner check above does by itself, since `NULL_KEY` is
  never equal to an owner;
- answer anyway, if that does no harm; or
- accept an [access key](#example-a-train-and-an-access-key) in place of the
  owner.

### How far to trust the owner

The region a message comes from is always true. The owner is as good as the
regions that person has visited: whoever runs one of those could alter it to
send messages in that person's name. For switching a light on, that does not
matter. For something valuable, use an access key as well.

## Example: a remote control

A button that starts and stops a rezzer, wherever each of them is. The rezzer's
name is owner-only, so it has no need to check who is asking.

The rezzer:

```lsl
register()
{
    integer result = hwRegisterName("Danceball Rezzer", HW_SCOPE_GRID | HW_OWNER_ONLY);
    if (result != HW_OK) llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }

    object_message(key region, key object, key script, key owner, string message)
    {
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
                                       HW_SCOPE_GRID, command);
        if (result == HW_OK) running = !running;
        else if (result == HW_ERR_NOT_FOUND) llOwnerSay("There is no rezzer out.");
        else llOwnerSay("The rezzer did not get that: " + (string)result);
    }
}
```

To have one of these in each of several regions, with each button working the
rezzer beside it, change `HW_SCOPE_GRID` to `HW_SCOPE_REGION` in both scripts.

## Example: an update server

A product that asks its creator's server, anywhere on the grid, whether there is
a newer version. The name is not owner-only, because the customers' objects
belong to the customers.

The server:

```lsl
string  gName = "Update Server";
integer gLatest = 12;

register()
{
    integer result = hwRegisterName(gName, HW_SCOPE_GRID);
    if (result == HW_ERR_IN_USE)
        llOwnerSay("Your update server is already running in another region.");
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
could mislead its owner.

Rez the server yourself, in a region you have been to. The product ignores an
answer whose owner the grid cannot confirm.

## Example: an open survey

Voting posts anywhere on the grid, owned by anyone, sending to one collector.
There is nothing to protect, so the collector never looks at the owner, and it
makes no difference whether the grid can confirm it.

The collector:

```lsl
integer gYes;
integer gNo;

register()
{
    integer result = hwRegisterName("Survey", HW_SCOPE_GRID);
    if (result != HW_OK) llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }

    object_message(key region, key object, key script, key owner, string message)
    {
        if (message == "yes") ++gYes;
        else if (message == "no") ++gNo;
        else return;
        llSetText("Yes: " + (string)gYes + "\nNo: " + (string)gNo, <1.0, 1.0, 1.0>, 1.0);
    }
}
```

A voting post, made by the collector's owner and given to anyone who wants one:

```lsl
string gAnswer = "yes";

default
{
    touch_start(integer count)
    {
        if (hwMessageName(llGetCreator(), "Survey", HW_SCOPE_GRID, gAnswer) == HW_OK)
            llSay(0, "Thank you.");
        else
            llSay(0, "The survey cannot be reached just now.");
    }
}
```

Even an open device should ignore what it does not understand, as this one does.
It also takes every vote at its word: nothing stops someone from voting twice.

## Example: a train and an access key

A train tells a control panel each time it reaches a new region. The panel must
hear it from places the owner has never been, so it checks a key that only the
two scripts know, and not the owner.

The key itself is never sent. Whoever received it could use it, and a message
might reach the wrong object. The train sends a signature made with the key
instead, and the time, so that an old message cannot be used again later.

The train:

```lsl
string gKey = "change this to something long and private";
string gRegion;

// Sends text to one of the owner's names, signed with the key.
integer signed(string name, string text)
{
    string stamped = (string)llGetUnixTime() + "|" + text;
    return hwMessageName(llGetOwner(), name, HW_SCOPE_GRID,
                         llHMAC(gKey, stamped, "sha256") + "|" + stamped);
}

default
{
    state_entry() { llSetTimerEvent(10.0); }

    timer()
    {
        string here = llGetRegionName();
        if (here == gRegion) return;
        if (signed("Train Control", here) == HW_OK) gRegion = here;
    }
}
```

The control panel:

```lsl
string gKey = "change this to something long and private";

// The text of a signed message, or "" if it is not genuine or is over a
// minute old.
string verified(string message)
{
    integer bar = llSubStringIndex(message, "|");
    if (bar < 1) return "";
    string stamped = llDeleteSubString(message, 0, bar);
    if (llGetSubString(message, 0, bar - 1) != llHMAC(gKey, stamped, "sha256")) return "";

    bar = llSubStringIndex(stamped, "|");
    if (llAbs(llGetUnixTime() - (integer)stamped) > 60) return "";
    return llDeleteSubString(stamped, 0, bar);
}

register()
{
    integer result = hwRegisterName("Train Control", HW_SCOPE_GRID);
    if (result != HW_OK) llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }

    object_message(key region, key object, key script, key owner, string message)
    {
        string place = verified(message);
        if (place != "") llSetText("The train is in " + place, <1.0, 1.0, 1.0>, 1.0);
    }
}
```

Make the scripts no-modify if anyone else can get at the objects, since the key
can be read in the source. Whoever runs a region can also read the scripts
running in it, so change the key if the train has been somewhere you do not
trust.

## Example: matching answers to questions

`HW_OK` means the message is waiting for the other script, not that the script
has dealt with it. When you need to know, ask for an answer, and number the
questions so that a late answer is not mistaken for the current one.

```lsl
integer gRequest;

ask(string question)
{
    ++gRequest;
    integer result = hwMessageName(llGetOwner(), "Scoreboard", HW_SCOPE_GRID,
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
    integer result = hwRegisterName("Scoreboard", HW_SCOPE_GRID | HW_OWNER_ONLY);
    if (result != HW_OK) llOwnerSay("Could not register: " + (string)result);
}

default
{
    state_entry() { register(); }
    on_rez(integer start) { register(); }

    object_message(key region, key object, key script, key owner, string message)
    {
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

## Who may register

Anyone, in any scope, wherever their scripts run. There is nothing to ask for
and nobody to approve it.

Where the grid cannot confirm the owner, the name still works. The difference is
that messages from that object arrive with `NULL_KEY` as the owner, and that
another object of yours, somewhere the grid can confirm you, may take the name.

## Limits

These are starting values and may change.

| Limit | Value |
| --- | --- |
| Message | 1024 bytes; a longer one is refused, not cut |
| Names for one script | 16 |
| Grid and nearby names for one owner | 256 |
| Calls through the grid for one object | 25 in 20 seconds |

Messages that stay within a region are not counted, whatever their scope.

## Worth knowing

- **Calls through the grid can wait.** These are grid and nearby registrations,
  and messages to another region. The script stops until the grid answers, for up
  to about five seconds, and its other events wait as they do during `llSleep`.
  The rest of the region is not held up. Messages within a region do not wait.
- **Changing state drops waiting messages**, as it drops every waiting event.
- **Sending shows where you are.** The receiver is told the sender's region. For
  something worn, that is where its wearer is.
