# LSL Scripter Heaven: the 2013 proposal

A restatement, not a transcript, of a proposal Jim Tarber published on
2013-06-18 for InWorldz: simple messaging between objects, and names to find
them by. It brought together InWorldz Mantis #285 (messaging) and #2106 (name
registration). Halcyon never implemented it.

Original: [LSL Scripter Heaven, archived](https://web.archive.org/web/20211201185941/https://jim.tarber.net/?m=201306)
(the second article on the page).

This records what was proposed then. The Homeworldz design that came from it is
[ADR 0041](adr/0041-object-messaging-and-names.md).

## Aim

A script should be able to send a message to any prim on the grid quickly and
reliably. A prim is addressed by its key, but an object gets a new key each time
it is rezzed, so scripts also need a lasting name that leads to the current key,
much as DNS leads from a domain name to an address.

## Interface

```lsl
integer IW_SCOPE_REGION = 0;
integer IW_SCOPE_GRID   = 1;

iwRegisterName(string name, integer scope)
iwDeregisterName(string name, integer scope)
list iwGetRegistration(key ownerKey, string name, integer scope)
key iwGetRegistrationKey(key ownerKey, string name, integer scope)

integer iwMessageObject(key object, string message)
integer iwMessageRemoteObject(key region, key object, key script, string message)

iwRegionShout(integer channel, string message)
```

## Name registration

### iwRegisterName

Registers the calling script under a name. The script, its prim, the region and
the object's owner are all taken from the caller.

- Names belong to an owner, so two owners may use the same name.
- `IW_SCOPE_REGION` makes the name visible to queries in that region only. An
  owner may hold the same name in several regions, once in each.
- `IW_SCOPE_GRID` makes it visible everywhere, and replaces every region-scope
  registration of that name.
- A newer registration replaces an older one.
- There is no need to renew a registration. It ends when the object is deleted
  or leaves the region, and a script that arrives in a new region must register
  again.

### iwDeregisterName

Removes a registration while the prim stays where it is. Most scripts would
never need it.

### iwGetRegistration

Returns `[region key, prim key, script key]`, the three values
`iwMessageRemoteObject` takes. Any owner's names may be queried, so that, for
example, a product can find its creator's update server after being sold.

### iwGetRegistrationKey

Returns the prim key alone, for use with `iwMessageObject`.

## Messaging

### iwMessageObject

Sends a string to a prim in the same region. The key may come from a
registration or from any other source, such as a listen, sensor or collision
event.

```lsl
key rezzer = iwGetRegistrationKey(llGetOwner(), "Danceball Rezzer", IW_SCOPE_REGION);
iwMessageObject(rezzer, "start");
```

### iwMessageRemoteObject

Sends a string to a prim anywhere on the grid.

- A `NULL_KEY` region means the current region.
- A `NULL_KEY` script means every script in the prim. This is less secure: where
  the object is modifiable, someone could add a script that listens in.
- The result is zero on success and non-zero on failure. Failure is the signal
  to look the name up again, since the target may have moved.

The article expects senders to handle failure themselves: wait about five
seconds, repeat the lookup, and send again, up to some number of attempts.

```lsl
integer send(key owner, string name, string message)
{
    integer attempt;
    for (attempt = 0; attempt < 5; ++attempt)
    {
        if (attempt) llSleep(5.0);
        list to = iwGetRegistration(owner, name, IW_SCOPE_GRID);
        if (llGetListLength(to) == 3 &&
            iwMessageRemoteObject(llList2Key(to, 0), llList2Key(to, 1),
                                  llList2Key(to, 2), message) == 0)
            return TRUE;
    }
    return FALSE;
}
```

## Chat across borders

The proposal also called for local chat (what avatars say, and `llSay` and its
variants) to carry over region borders at its usual range.

`iwRegionShout` extends `llRegionSay` to the region's immediate neighbors. Like
`llRegionSay`, it may not use channel 0.

## Left unsaid

The article does not say which event delivers a message to the receiving script,
or give limits on message size, send rate or number of names.
