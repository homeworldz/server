# ADR 0042: Inventory Archives (IAR)

Status: Proposed

This ADR records **current expectation and intent**, not a commitment, and is
expected to be revised as evidence arrives. Nothing in it is built.

An inventory archive carries a folder of somebody's inventory, with the assets
it needs, between grids or into a backup. This says how Homeworldz should load
and save one. Region archives are a separate tool, which exists:
[ARCHIVES.md](../ARCHIVES.md).

## What an archive holds

A gzipped tar, as a region archive is:

| Path | Holds |
| --- | --- |
| `archive.xml` | the format's version |
| `inventory/<name>__<uuid>/…` | a folder, its children inside it |
| `inventory/…/<name>_<uuid>.xml` | an item: name, types, creator, owner, permissions, sale, flags, asset id |
| `assets/<uuid>_<type>.<ext>` | the bytes, exactly as in a region archive |
| `userprofiles/` | the names of creators, in older archives |

The layout is taken from Halcyon's archiver. Its load and save are both switched
off in the source we have, so no archive of its making is known to exist. The
OpenSim side must be checked against real files before anything is written.

## Decision

### The grid does it, not a region

A region archive goes into a region's own directory. Inventory belongs to the
grid: it is the grid's database, and an item may exist only when the vault holds
its bytes ([ADR 0026](0026-vault-authoritative-inventory-assets.md)). A region
is not trusted to say who made something or what its permissions are
([ADR 0028](0028-untrusted-region-trust-model.md)), so it cannot be the one that
loads or saves.

The reading and converting are the same work as for a region archive, and that
exists in C++ while the grid is Go. The converter should be run by the grid's
operator host as a separate process, given an archive and answering with
converted assets and a list of items, and holding no credentials. The grid then
checks and commits what it is given as it would an upload. Writing the converter
again in Go would leave two that must agree on every object.

### Who may load one

**First, only the grid operator**, from the command line, into a named user's
inventory. **Later, users into their own**, once there are limits on size and
rate, and an answer to the first open question below. Nobody loads into another
user's inventory through the grid's API.

### Creators and owners

- The **owner** is the user it is loaded for.
- *Settled for region archives on 2026-12-29, and to be the same here:* a creator
  keeps the archive's id, with an account that stands for them
  ([ARCHIVES.md](../ARCHIVES.md#name-the-creators)). What follows was the
  proposal before that.
- A **creator** in the archive is a claim by whoever wrote the file.
  `inventory_items.creator_user_id` refers to a user of this grid, so a foreign
  id cannot be stored there, and a local one must not be taken on the archive's
  word. It is stored as unknown (null).
- What the archive said is kept: the original creator id, their name and grid if
  given, and the original item and asset ids. The place for it is
  `assets.provenance`, which exists for this, and a matching column on items.
- The operator may give a list of people known on both grids, as `--person` does
  for region archives. Users may not: it would let anyone sign another's name.

### Asset ids

As for region archives: every asset gets a new id, made from its old id and its
content, and every mention of it is rewritten. Keeping the old ids is not safe.
An id's bytes never change ([ADR 0020](0020-asset-origin-and-replication.md)), so
an archive whose id is already in use here with other bytes could not be loaded,
and one that names an id here without carrying it would be asking for somebody
else's asset. An item whose asset is not in the archive is therefore left out.

Loading the same archive twice makes a second set of items over the same assets.
Identical bytes are one blob whatever ids name them
([ADR 0027](0027-asset-blob-instance-separation.md)).

### The vault

Order matters: all assets into the vault first, then the items in one
transaction. An interrupted load then leaves only assets nobody refers to, which
collection removes, and never an item without its bytes. The grid walks each
object's references itself, as it does for any item, and does not take the
converter's list for it.

### Folders

- Everything goes under **one new folder** named for the archive and the date.
  Nothing is merged into existing folders, so a load can be undone by deleting
  one folder.
- System folders in the archive (Clothing, Objects, Trash) become ordinary
  folders inside it. A user has one of each, by a unique index, and an archive
  must not make another. Trash and Lost And Found are left out unless asked for.
- Names are cut to 255 characters, and an empty name is filled in. The grid
  requires both.
- Links are resolved after every item exists. One that points outside the
  archive is left out and reported.
- Item types the grid does not accept in inventory are left out and reported.

### Permissions

**Loading** keeps each item's masks as archived, less anything that is not a
permission known here. Old content with every bit set does not gain Export.
Sale settings and groups are cleared.

**Saving** is an enforcement boundary, as ADR 0028 requires. An item leaves only
if its asset allows export **and** this owner's copy does. The same is asked of
every asset inside it: one no-export script in an object keeps the object back,
and the report says which. The archive records the masks and the creators as
they are here. A user's own creations always pass.

### Loading and saving compared

| | Load | Save |
| --- | --- | --- |
| Source | an untrusted file | the grid's own inventory and vault |
| Main risk | false claims, hostile files | content leaving against its creator's wishes |
| First version | operator only | operator, for a user, permission-filtered |
| Later | users, with limits | users, for themselves |
| Format | both layouts, older and newer | OpenSim's current one, objects as XML |

Loading comes first. It is what somebody moving here needs, and most of it
exists. Saving needs a writer for object XML, which nothing here has, and which
region archives would share.

## What it depends on

- Real archives to test against. None has been found on the development machine.
- An unknown creator must work everywhere an item can go. Taking a no-copy item
  out of an object's contents, and rolling back a failed rez, write the creator
  to `inventory_items` without turning the zero id into null, as ordinary
  creation does. By reading, both would be refused for an unknown creator. That
  should be tested and fixed first, and it matters already for objects from
  region archives.

## Open questions for the owner

1. **May users load archives themselves?** It is how people bring what they made,
   and also how people bring what they copied. If yes, should loaded items be
   marked as such where others can see it, or be kept from being given or sold
   until somebody vouches for them?
2. **May an operator's save ignore permissions?** A complete backup of a user
   would need it, and it would be a way around every creator's wishes. This ADR
   says no, and leaves complete backups to database and vault backups.
3. **Should content with an unknown creator be exportable from here?** Its real
   creator cannot be asked.
4. **Should next-owner permissions be applied on load?** If the person loading is
   not the archive's owner, it amounts to a transfer. The region archive tool
   keeps the masks as they are, since it is an operator moving a region.
5. **Who may state that two accounts are the same person?** Only the operator, in
   this draft. Creator-signed assets (ADR 0028) could answer it properly.
6. **What limits suit a user's load?** Size, number of items, and how often.

## Relationship to other ADRs

- [ADR 0020](0020-asset-origin-and-replication.md): why ids are not kept.
- [ADR 0026](0026-vault-authoritative-inventory-assets.md): bytes before items.
- [ADR 0027](0027-asset-blob-instance-separation.md): blobs, assets, export.
- [ADR 0028](0028-untrusted-region-trust-model.md): export as a boundary.
