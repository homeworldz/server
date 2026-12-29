# Restoring a Region Archive

`homeworldz-oar` puts an OpenSim or Halcyon region archive (an `.oar` file) into
a Homeworldz region: its objects and what is inside them, the assets they use,
the ground, the parcels, and the region settings that have a place here.

It works on a **stopped** region's data directory. It does not talk to the grid,
and it does not write archives. Inventory archives (`.iar`) are a separate
matter, planned in
[ADR 0042](adr/0042-inventory-archives.md).

## Restore one

1. Find the UUID of the user who will own everything. It must be a user of this
   grid; the tool cannot check that it is.
2. Look first. This writes nothing:

   ```
   homeworldz-oar --data var/region --owner <user-uuid> --dry-run old-region.oar
   ```

3. Stop the region, and run the same command without `--dry-run`. If the region
   already holds objects, say what to do with them: `--replace` puts the archive
   in their place, and `--merge` adds its objects and leaves the ground, parcels
   and settings alone.
4. Start the region.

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
- **Creator.** Somebody the archive names is unknown here, and is recorded as
  unknown, unless `--person` says who they are. An archive is a file anyone can
  edit, so its word that a user of this grid made something is not taken: give
  `--person` only for people you know. The ids it gave are in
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
