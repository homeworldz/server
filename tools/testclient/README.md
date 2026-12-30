# LibreMetaverse TestClient — Homeworldz test harness

Using the LibreMetaverse (LMV) **TestClient** as an external, headless load- and
movement-testing client for a Homeworldz grid. TestClient is an independent
implementation of the same viewer-facing LLUDP + capabilities + XML-RPC login
protocol Homeworldz targets, so it doubles as a second-client compatibility
probe. Its `ClientManager` can drive many bots at once (mass login via
`--file`), which is the load-testing path.

- Upstream: <https://github.com/cinderblocks/libremetaverse> (BSD-3-Clause).
- The clone lives at `tools/libremetaverse/` and is **gitignored** (reproducible
  external dependency, not vendored):
  `git clone https://github.com/cinderblocks/libremetaverse.git tools/libremetaverse`
- The local clone is checked out at tag **`v3.1.3`**. That release fixes the
  Roslyn source-generator pin (below) and the `Baker.ApplyTint`
  `IndexOutOfRangeException` we reported (plus the same guard in
  `MultiplyLayerFromAlpha` and a bake-mask TGA path fix), so the LMV
  client-side baker that previously crashed on the default outfit should now
  work — re-test before assuming a bot exercises the server bake.

## Build requirement: .NET 10 SDK

LMV's build uses Roslyn **source generators** (`SourceGenerators/*`) that emit
`PacketType`, `ObjectUpdatePacket`, `VisualParam`, grass/tree/skeleton types,
etc. from `data/message_template.msg` and the `linden/**` XML.

- Before v3.1.3, the generator projects pinned `Microsoft.CodeAnalysis.CSharp`
  **5.6.0** (Roslyn 5.x); a Roslyn 4.x host (e.g. .NET SDK 9) **silently
  skipped** them and the build failed with ~74 `CS0246` "type not found"
  errors. v3.1.3 pins **4.14.0** instead (matching VS 2022 17.14 / current
  SDK compilers), so the silent-skip trap is gone.
- The projects still multi-target **`net10.0`**, so building the pristine tree
  needs the **.NET 10 SDK** — but the failure without it is now an explicit
  `NETSDK1045`, not silently missing generated types. Install machine-wide, or
  per-user without admin:
  `Invoke-WebRequest https://dot.net/v1/dotnet-install.ps1 -OutFile dotnet-install.ps1; ./dotnet-install.ps1 -Channel 10.0` (installs to `~/.dotnet`).

Build (with a .NET 10 `dotnet`, e.g. `~/.dotnet/dotnet`):

```sh
dotnet build -c Release tools/libremetaverse/Programs/examples/TestClient/TestClient.csproj
```

## Local Homeworldz stack (verified working)

- Login URI: `http://127.0.0.1:42000/login`.
- Provisioned dev regions come from `config/regions.json`: **Welcome**
  (`11111111-1111-4111-8111-111111111111`, key `homeworldz-local-primary`) and
  **Sandbox** (`22222222-…`, key `homeworldz-local-secondary`).

```sh
# grid on :42000 (uses config/{grid,db}.ini + regions.json; does not auto-migrate)
go run ./grid/cmd/grid -config config

# region "Welcome" on :42001/:42002 — use a CURRENT region build.
# build/default and build/vcpkg (Jul 13) are stale and DO NOT register with the
# grid; build/verify-crossed-region (Jul 18) registers correctly. When in doubt
# rebuild with scripts/build-region.ps1.
build/verify-crossed-region/region/homeworldz-region.exe --config config/region.ini \
  --region-id 11111111-1111-4111-8111-111111111111 --access-key homeworldz-local-primary
```

Verify the region is online (should list Welcome with a lease):
`curl -H "Authorization: Bearer homeworldz-local-development" http://127.0.0.1:42000/api/v1/regions`

Create a viewer account (internal API needs the service token). Username splits
to first/last at login, so `test.bot` → first `test`, last `bot`:

```sh
curl -X POST http://127.0.0.1:42000/api/v1/users \
  -H "Content-Type: application/json" \
  -H "Authorization: Bearer homeworldz-local-development" \
  -d '{"username":"test.bot","password":"testpass123"}'
```

Run TestClient (once built; `<dll>` = `.../bin/Release/net9.0/TestClient.dll`):

```sh
dotnet <dll> --first test --last bot --pass testpass123 \
  --loginuri="http://127.0.0.1:42000/login" --nogui
```

`--nogui` logs the bot in and idles (no console prompt). CLI also supports
`--file userlist.txt` (many bots — the load path), `--startpos "sim/x/y/z"`,
`--scriptfile <cmds.txt>`. Movement commands include `goto`, `moveto`,
`forward`, `jump`, `fly`, `location`; a scriptfile ending in `quit` drives a run
to completion.

## Friends test (two bots)

`friends/` is a scripted test on the LibreMetaverse library rather than on
TestClient: two bots go through friendship offers, the online and map rights, a
friend who hides, and messages between them, and each reply is checked. It also
checks what the land's owner list and a script say about a friend who hides. It
prints `PASS` or `FAIL` for each and exits 0 when all pass.

It takes LibreMetaverse from the clone's `bin/net10.0`, so build TestClient
first (above). `../run-local.sh` starts a local grid, Welcome and Sandbox, makes two
accounts, runs the test and stops everything:

```sh
tools/testclient/run-local.sh friends
```

Against a running grid, with two existing accounts that are not friends:

```sh
HOMEWORLDZ_BOT_PASSWORD=... dotnet tools/testclient/friends/bin/Release/net10.0/friends.dll \
  https://<grid>/login first.last first.last
```

## Object messages test (one or two bots)

`messages/` is built and run the same way, with `run-local.sh messages`. A bot
rezzes scripted boxes in Welcome and Sandbox that send to each other by
registered name (ADR 0041), then drags one over the border and checks that its
name went with it. It then wears one, and checks the same by teleport and on
foot.

With a second account that has never been in Sandbox, it also checks that a
message from that account's box arrives without an owner once the box is there.
Such an account stays usable, since the test never takes it into Sandbox; the
friends and vehicle tests do. The
boxes delete themselves, so it may be run against a live grid.

## Land test (two bots)

`run-local.sh land` gives the first bot both local regions until the end of the
run. The second then goes about Sandbox while the first changes what a plot
there allows: scripts, objects from outside, flying, entry (from another region
too) and auto-return, which must leave alone what a visitor wears. At the end
the visitor is banned from the estate, and must be logged out and kept out.

## Vehicle test (two bots)

`run-local.sh vehicles` has the first bot build a car, sit in it and drive it by
the controls its script takes, over the border from Welcome into Sandbox and
around there. It then checks a move target, a force that holds something up, and
a push that lifts the second bot. The things it builds delete themselves, so it
may be run against a live grid as the friends test is.

## Outfit test (two bots)

`run-local.sh outfit` logs in two bots that send no appearance of their own.
Each must see the other dressed by the region, and one then asks for its own
bake as a viewer does. The region must go on answering all the while.

## Materials test (two bots)

`run-local.sh materials` has a bot give a box a normal and specular map in
Welcome, where the other must see it at once, then take it and put it down in
Sandbox, which must know what the maps are.

## Features test (two bots)

`run-local.sh features` has a bot make a box flexible and light it in Welcome,
where the other must see both and may change neither, then take it and put it
down in Sandbox, and plant a tree and some grass there.

## Login compatibility analysis (static, LMV ↔ Homeworldz)

`grid/internal/httpapi/viewer_login.go` vs LMV `LoginResponseData.cs`:

- Homeworldz `/login` is the standard XML-RPC `login_to_simulator`: expects
  `first`/`last`/`passwd` (`$1$` + 32-hex MD5), returns `login`, `agent_id`,
  `session_id`, `secure_session_id`, `circuit_code`, `sim_ip`, `sim_port`,
  `region_x/y`, `region_size_x/y`, `look_at`, `seed_capability`,
  `inventory-root`/`-skeleton`, library folders, `login-flags`, `gestures`,
  `buddy-list`.
- LMV consumes exactly this set. Fields Homeworldz omits (`home`, `agent_access`)
  are tolerated — `ParseHome` only throws on a *malformed* `home`; absent it
  defaults to zero.
- The *field set* matches. But the **transport does not** — see the live
  result below.

## Live smoke-test result (2026-07-21) — PASSING

First run failed at login with `Expected </methodResponse>`: **modern
LibreMetaverse uses LLSD login** (`LibreMetaverse/Login.cs` builds an LLSD
`OSDMap` `~:1000`, POSTs it via `PostAsync(loginUri, OSDFormat.Xml, …)` `~:1074`,
parses the reply with `OSDParser.Deserialize` `~:1167`), while Homeworldz's
`/login` implemented only the legacy XML-RPC `login_to_simulator` that Firestorm
7.2.4 uses.

**Resolved:** Homeworldz `/login` now supports **both** — it dispatches on the
request document type (`<methodCall>` → XML-RPC as before; `<llsd>` → LLSD),
sharing all auth/region/inventory logic (`resolveViewerLogin`) and serializing
either format (`grid/internal/httpapi/viewer_login.go` +
`viewer_login_llsd.go`, committed `787bf97`).

With that in place the smoke test **passes end to end**:

```
Login Success: Welcome to Homeworldz Local
Logged in test bot
CurrentSim: 'Welcome (127.0.0.1:42002)' Position: <178, 161, 25.031677>
```

TestClient logs in over LLSD, establishes the region UDP circuit (:42002), and
holds a live in-world avatar position. Verified that the legacy XML-RPC login
still returns a valid `<methodResponse>` and the httpapi tests pass, so
Firestorm is unaffected.

## Cloud same-grid test + LMV compatibility findings (2026-07-22)

LLSD login was deployed to the OVH cloud grid (`grid.homeworldz.com`; see the
deployment memory), and a same-grid test was run: 4 LMV bots
(`cloudbot0..3.tester`) plus two Firestorm avatars (Jim + Fae) on the **same**
cloud grid.

**What works against Homeworldz (LMV):** LLSD login; presence; the **People/
Nearby list**; the **minimap** (fed from ObjectUpdate, not CoarseLocationUpdate);
avatar **movement** (control-flag `forward` walked the avatar ~16 m); ~8-bot
concurrent login load; and bots are **visible** to Firestorm viewers on the
same grid (as clouds). (An earlier "bots invisible" scare was purely
**cross-grid** — bots on the local dev grid, viewers on the cloud grid.)

**Gaps to reach full LMV parity (Homeworldz-side, share-ready for Cinder):**

1. **Inventory-descendents capabilities** — RESOLVED (2026-07-25).
   `FetchInventoryDescendents2` was already advertised (grid-hosted), but its
   category maps omitted `agent_id`, so LMV recorded scanned folders (including
   the COF) with owner `UUID.Zero`; since LMV picks the fetch capability by
   `ownerID == AgentID`, the COF contents fetch was misrouted to
   `FetchLibDescendents2` — which didn't exist — and the wearables fetch came
   back empty (→ no client bake). Fixed by emitting `agent_id` + `version` in
   every category map and implementing + advertising `FetchLibDescendents2`
   (grid `/caps/inventory/library-descendents/{session}`, serving the fixed
   Library catalog). Verified by replaying LMV's exact LLSD requests against
   the live grid.
2. **HTTP asset fetch fails for LMV** — RESOLVED (fixed during the server-side
   baking work: the `GetTexture`/`ViewerAsset` caps now accept the slashless
   `?<type>_id=<uuid>` query form LMV sends). Confirmed 2026-07-26: a bot
   downloaded all six wearables and their textures over these caps and
   completed a client-side bake.
3. **Logout not handled → ghost avatars** — RESOLVED (2026-07-24). Every
   avatar-removal path (clean logout, session invalidation, duplicate-login
   replacement, teleport/crossing retirement) now broadcasts `KillObject`, and
   lost connections are retired by missed ping replies
   (`region.connection_timeout_seconds`, default 60 s). Verified live in
   Firestorm and by force-killing a bot.

**Recommended direction (Cinder Roxley, LMV maintainer):** implement
**server-side (region) appearance baking**. If the region composites the bake
layers from a user's worn wearables and serves baked textures, then *every*
client — headless LMV bots, thin viewers, anything — rezzes correctly with no
client-side baking, which **supersedes** chasing gaps #1/#2 for appearance. It's
a natural C++ region job (Homeworldz already has inventory, asset blobs, a
`baked_texture_cache`, and legacy-baking groundwork); output needs JPEG2000
encoding (C++ **OpenJPEG**; Cinder's .NET **CoreJ2K** and SL's open-source
server-side-appearance "Sunshine" are references). Also noted for the future:
**WebRTC voice** (SL's current path; Firestorm also supports Vivox).
