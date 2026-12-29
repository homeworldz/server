# Restoring a Region Archive

`homeworldz-oar` puts an OpenSim or Halcyon region archive (an `.oar` file) into
a Homeworldz region: its objects and what is inside them, the assets they use,
the ground, the parcels, and the region settings that have a place here.

It works on a **stopped** region's data directory. It does not talk to the grid;
the grid's own `restored-creators` names the people whose work is in the archive.
It does not write archives. Inventory archives (`.iar`) are a separate
matter, planned in
[ADR 0042](adr/0042-inventory-archives.md).

## Restore one

1. Find the UUID of the user who will own everything. It must be a user of this
   grid; the tool cannot check that it is.
2. Look first. This writes nothing:

   ```
   homeworldz-oar --data var/region --owner <user-uuid> --dry-run old-region.oar
   ```

3. Name the creators, as [below](#name-the-creators), or they are recorded as
   unknown.
4. Stop the region, and run the same command without `--dry-run`, with
   `--creators admitted.txt`. If the region
   already holds objects, say what to do with them: `--replace` puts the archive
   in their place, and `--merge` adds its objects and leaves the ground, parcels
   and settings alone.
5. Start the region.

`--help` lists the other options. The ones most often needed:

| Option | For |
| --- | --- |
| `--size 512x256` | a region whose size the archive does not state, or states wrongly |
| `--region <name>` | an OpenSim archive that holds several regions; without it the tool lists them |
| `--person <old>=<new>` | somebody of the old grid who has an account here; repeat for each |
| `--no-terrain`, `--no-parcels`, `--no-settings` | leaving one of those as it is |
| `--all` | listing everything left out, not the first twenty |

The archive's ground and parcels must be the region's own size, which the grid
provisions. A region's data must not be given to the tool at one size and
started at another: the region would discard the parcels and the ground.

## Name the creators

Most people whose work is in an old archive have no account here. Each is given
one that stands for them, under the id they had, so that their work names them
wherever it is taken. Nobody can log in to it.

```
homeworldz-oar --owner <user-uuid> --list-creators creators.json old-region.oar
restored-creators -config /etc/homeworldz/grid admit creators.json admitted.txt
```

The first reads the archive and writes who made things in it. The second runs on
the grid host, and writes the list that `--creators` takes. Running either again
is harmless.

| What is known of a creator | Shown as |
| --- | --- |
| Their id has an account here | that account |
| Their id is on a list of a closed grid's residents | `First Last (InWorldz)`, by the list's name |
| The archive names their home grid | `First Last (HG)`; that grid is asked for the name |
| The archive has only a name | `First Last (Restored)`, or `admit -from <label>` |
| No name | `User00001 Unknown (Restored)` |
| A name that belongs to somebody else we know | as unknown, and reported |

The last is for an archive that gives a made-up id a trusted name. Letters that
pass for each other count as the same. It may also be the same person on another
grid, so if one is genuine, `restored-creators approve <uuid>` shows the name.
`approve <uuid> <name>` sets one that is learnt later.

`restored-creators residents <grid> <list.txt>` records a closed grid's people,
one `uuid name` to a line.

### When one of them registers

A registration under the name of somebody on a closed grid's list is held, so
that nobody can pass for them. They get a code at the address they registered
with, as everybody does, and another goes to the address the old grid had. With
both codes the account takes the id they had, and what they made is theirs.

An old address may no longer work, or not be known. Then an operator decides:

```
restored-creators -config /etc/homeworldz/grid held
restored-creators -config /etc/homeworldz/grid decide julia.hathor same
```

`same` gives the account the old id. `new` lets somebody else have the name, with
an id of their own. `refuse` removes the registration. The old id can only be
taken up while registering, since everything a finished account owns names its id.

`restored-creators emails <list.txt>` records the old addresses, one
`uuid address` to a line. They are used for that one message, are not copied to
an account, and are not given to regions.

### When one of them wants their work removed

A creator has the final say over their work, whoever has it now. Be sure of who
is asking first. Then, on the grid host:

```
find-creator -config /etc/homeworldz/grid <uuid>
find-creator -config /etc/homeworldz/grid <uuid> --remove
```

The first lists what they made, in every running region, inside objects, and in
every inventory. The second removes it after asking; `-y` does not ask. Nothing
happens to anybody's work until this is run. A region that is not running cannot
be looked in and is listed as not checked, so run it again when it is back,
within 30 days. Run it again after restoring another archive too.

What is all theirs goes whole. What somebody else built stays, and only their
work goes out of it:

| Theirs | Becomes |
| --- | --- |
| A part they made | a plain box of the same size, in the same place, naming nobody |
| A texture on a surface | blank |
| A mesh or a sculpted shape | a plain box |
| A normal or specular map, or a glTF material | nothing |
| A sound or particles | nothing |
| An item in the contents | nothing |

An archive says who made each part and each item, but not who made a texture, a
mesh or a sound. No grid before this one kept that. One is known to be theirs if:

- an item for it, in any contents or inventory, names them as its creator;
- they uploaded it here; or
- they say so. Put the ids they give in a file, for `--assets <file>`.

Nothing is guessed. One that an item says somebody else made is left alone, and
the count of those that nothing tells about is shown.

Some things are found but left alone, and the list says why:

- What they own themselves.
- What somebody is wearing.
- What is not known to have come from an archive. This matters once they have an
  account here: anything made, or taken into inventory or put down again, since
  they registered looks new. `--all` includes it.

Clothing and notecards that somebody else made are not looked into.

The owner of a region gets the list as a message before anything goes from it,
and everybody else who loses something is told afterwards. Neither message says
that they did anything wrong.

What was removed is kept for 30 days. `--kept` lists it, and `--put-back <id>` or
`--put-back all` returns it to the inventory of whoever had it: to the folder it
was in, or to Lost and Found if it was in a region. A build that was made plain
stays so, and what comes back is a copy of it as it was.

Home grids are asked with OpenSim's `get_user_info`. Only public addresses are
contacted, since the addresses come from the archive.

## Undo it

```
homeworldz-oar --data var/region --undo
```

Before changing anything, a restore copies the region's previous state to
`oar-backup-<date>-<time>` in the data directory. `--undo` puts the latest of
those back. It goes back to **that moment**: whatever was done in the region
since the restore is lost with it. Undoing again goes back to the restore before.

Everything is read, converted and checked before the region is touched. If
putting it in place fails, the region is left as it was. If the machine stops in
the middle of that, the tool says so when next run, and `--undo` finishes the
job.

Delete the copies once the restore has proved good, but keep
`provenance.json` from them. It is the only record of who made what.

## Who owns and made it

- **Owner.** Everything becomes the property of the `--owner`. Groups are
  cleared, since the old grid's groups are not here.
- **Creator.** The id the archive gives, if it is in the list given with
  `--creators`, and otherwise unknown. An archive is a file anyone can edit, so a
  creator it names is a claim. `--person` puts an account here in place of an old
  id: give it only for people you know. The ids the archive gave are always in
  `provenance.json`, by object, item and parcel.
- **Permissions** are kept as they stand in the archive. Old content that says
  "every permission there is" does not gain Export by it.
- **Parcel access and ban lists** keep only the people given with `--person`.

## What is not kept

The tool counts each of these when it meets one.

| In the archive | What happens |
| --- | --- |
| Flexible paths, lights, projectors, reflection probes | the prim is restored without it |
| Normal and specular maps, glTF materials, media on faces | the prim is restored without it |
| Prices, for-sale settings, paid parcel passes | cleared |
| Collision sounds, stand targets, script access pins, keyframed motion, linkset data | the prim is restored without it |
| Scripts' saved states and compiled scripts | left out; each script starts afresh from its source |
| Trees and grass, temporary objects, objects outside the region | left out |
| An item in contents whose asset is not in the archive | left out |
| Several objects taken as one item, and objects in Halcyon's binary form, inside contents | left out |
| Damage, resale, pushing, maturity and other region rules; telehubs | not set |
| Landmarks | kept, but they point at the old grid |

A malformed object is left out and the rest restored. A malformed archive is
refused whole.

## Afterward

- **The first start is slower.** The region registers each asset with the grid,
  one request each.
- **Mesh** appears in viewers at once. The form the Homeworldz client uses is
  made by the grid when it is first asked for.
- **Asset ids are new.** The tool gives every asset a new id and changes every
  mention of it, in objects, scripts, notecards, gestures and wearables. An id
  that a script builds from pieces, or is told from outside, is not changed.
- **Assets enter the vault when they enter inventory**, as with anything else
  that stands in a region. Until something is taken, the region's own backups
  are the only copy.

## Limits

An archive is not trusted. Its file names are never used as paths; its XML may
not declare entities; and these bounds apply:

| | Limit |
| --- | --- |
| Everything, unpacked | 16 GiB |
| One file in it | 64 MiB |
| Number of files | 2,000,000 |
| Objects, scripts and notecards together | 2 GiB, which are held in memory |
| Region | 256 to 4096 m a side; parcels only where the region can store them (up to about 8 km²) |
