// Flexible prims, lights, trees and grass, as a viewer makes and sees them: A makes a
// box flexible and lights it in Welcome, where B must see both and may change
// neither, takes the box, puts it down in Sandbox, and plants a tree and some
// grass.
//
// features <login uri> <first.last of A> <first.last of B>
// HOMEWORLDZ_BOT_PASSWORD holds the password of both. For a local grid
// (run-local.sh features). It takes about half a minute.
using LibreMetaverse;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length != 3 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: features <login uri> <first.last> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
    return 2;
}
int bad = 0;
void Check(string what, bool ok, object saw = null) {
    Console.WriteLine(ok ? $"PASS {what}" : $"FAIL {what}  saw: {saw}");
    if (!ok) bad++;
}
async Task<bool> Until(Func<bool> done, double seconds = 15) {
    for (int i = 0; i < seconds * 10 && !done(); i++) await Task.Delay(100);
    return done();
}
async Task<GridClient> Login(string account, string region) {
    var made = new GridClient();
    made.Settings.Agent.SendAppearance = false;
    var name = account.Split('.', 2);
    if (!await made.Network.LoginAsync(new LoginParams(made, name[0], name[1], pass, "features-test", "1.0", args[0]) {
            Start = NetworkManager.StartLocation(region, 200, 148, 30)
        })) throw new Exception("login: " + made.Network.LoginMessage);
    if (!await Until(() => made.Network.CurrentSim?.Caps?.CapabilityURI("RenderMaterials") != null))
        throw new Exception("no features capability in " + region);
    await Task.Delay(2000);
    return made;
}
async Task<Primitive> Appears(GridClient who, Action make) {
    var all = who.Network.CurrentSim.ObjectsPrimitives;
    var before = all.Keys.ToHashSet();
    make();
    Primitive box = null;
    await Until(() => (box = all.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && p.OwnerID == who.Self.AgentID)) != null
                      || (box = all.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && Vector3.Distance(p.Position, who.Self.SimPosition) < 12)) != null);
    return box ?? throw new Exception("nothing appeared in " + who.Network.CurrentSim.Name);
}

Primitive Seen(GridClient who, uint id) => who.Network.CurrentSim.ObjectsPrimitives.GetValueOrDefault(id);
bool Bends(Primitive p) => p?.PrimData.PathCurve == PathCurve.Flexible && p.Flexible is { } f && f.Softness == 3
    && Math.Abs(f.Gravity - 0.3f) < .01f && Math.Abs(f.Drag - 2f) < .01f && Math.Abs(f.Wind - 1.5f) < .01f
    && Math.Abs(f.Tension - 1f) < .01f && Vector3.Distance(f.Force, new Vector3(.5f, 0, -1)) < .01f;
bool Shines(Primitive p) => p?.Light is { } l && Math.Abs(l.Radius - 10f) < .01f && Math.Abs(l.Falloff - .75f) < .01f
    && Math.Abs(l.Intensity - .8f) < .01f && Math.Abs(l.Color.R - 1f) < .01f && Math.Abs(l.Color.G - .5f) < .01f;
string Say(Primitive p) => p == null ? "nothing" : $"path {p.PrimData.PathCurve}, flexible {p.Flexible}, light {p.Light}, kind {p.PrimData.PCode}, state {p.PrimData.State}, tree {p.TreeSpecies}, size {p.Scale}, at {p.Position}";
var bend = new Primitive.FlexibleData { Softness = 3, Gravity = .3f, Drag = 2f, Wind = 1.5f, Tension = 1f, Force = new Vector3(.5f, 0, -1) };
var lamp = new Primitive.LightData { Color = new Color4(1f, .5f, 0f, 1f), Intensity = .8f, Radius = 10f, Falloff = .75f };

// The kinds of block in the last update a bot was sent of an object. The library
// keeps the last value of a block that an update leaves out, so what is gone is
// looked for here.
var blocks = new System.Collections.Concurrent.ConcurrentDictionary<(GridClient, uint), string>();
void Watch(GridClient who) => who.Network.RegisterCallback(LibreMetaverse.Packets.PacketType.ObjectUpdate, (_, e) => {
    foreach (var said in ((LibreMetaverse.Packets.ObjectUpdatePacket)e.Packet).ObjectData) {
        var kinds = new List<string>();
        var bytes = said.ExtraParams;
        for (int at = 1; at + 6 <= bytes.Length; at += 6 + (int)Utils.BytesToUInt(bytes, at + 2)) kinds.Add($"{Utils.BytesToUInt16(bytes, at):x}");
        blocks[(who, said.ID)] = string.Join(" ", kinds);
    }
});
bool Sent(GridClient who, uint id, string kinds) => blocks.TryGetValue((who, id), out var last) && last == kinds;

var a = await Login(args[1], "Welcome");
Watch(a);
var b = await Login(args[2], "Welcome");
var built = await Appears(a, () => a.Objects.AddPrim(a.Network.CurrentSim, ObjectManager.BuildBasicShape(PrimType.Box), UUID.Zero,
    a.Self.SimPosition + new Vector3(3, 0, 1), new Vector3(1, 1, 1), Quaternion.Identity));
Check("the other bot sees a plain box", await Until(() => Seen(b, built.LocalID) is { } p && p.PrimData.PathCurve == PathCurve.Line), Say(Seen(b, built.LocalID)));

// As a viewer does it: the block, and the path that says whether it is used.
void Bend(GridClient who, bool on, uint id = 0) {
    if (id == 0) id = built.LocalID;
    var where = who.Network.CurrentSim;
    if (on) who.Objects.SetFlexible(where, id, bend); else who.Objects.SetExtraParamOff(where, id, ExtraParamType.Flexible);
    var shape = Seen(who, id).PrimData;
    shape.PathCurve = on ? PathCurve.Flexible : PathCurve.Line;
    who.Objects.SetShape(where, id, shape);
}

// A stranger's edits are refused. Asked for first, so that nothing here hides one that took.
b.Objects.SetLight(b.Network.CurrentSim, built.LocalID, lamp);
Bend(b, true);
await Task.Delay(2000);
Check("a stranger changes neither", Seen(a, built.LocalID)?.PrimData.PathCurve == PathCurve.Line && Sent(a, built.LocalID, ""), Say(Seen(a, built.LocalID)));

Bend(a, true);
Check("made flexible, the other bot sees it", await Until(() => Bends(Seen(b, built.LocalID))), Say(Seen(b, built.LocalID)));
a.Objects.SetLight(a.Network.CurrentSim, built.LocalID, lamp);
Check("lit, the other bot sees that too", await Until(() => Shines(Seen(b, built.LocalID)) && Bends(Seen(b, built.LocalID))), Say(Seen(b, built.LocalID)));

InventoryItem taken = null;
a.Inventory.ItemReceived += (_, e) => { if (e.Item is InventoryObject) taken = e.Item; };
var folder = a.Inventory.FindFolderForType(AssetType.Object);
a.Inventory.RequestDeRezToInventory(built.LocalID, DeRezDestination.AgentInventoryTake, folder, UUID.Random());
Check("the box is taken", await Until(() => Seen(a, built.LocalID) == null));
await Task.Delay(2000);
var held = (await a.Inventory.FolderContentsAsync(folder, a.Self.AgentID, false, true, InventorySortOrder.ByName, CancellationToken.None))
    ?.OfType<InventoryObject>().FirstOrDefault() ?? taken as InventoryObject;
Check("and is in the inventory", held != null);
await a.Network.LogoutAsync();
await b.Network.LogoutAsync();
await Task.Delay(2000);

var again = await Login(args[1], "Sandbox");
var sim = again.Network.CurrentSim;
Watch(again);
var put = await Appears(again, () => again.Inventory.RequestRezFromInventory(sim, Quaternion.Identity,
    again.Self.SimPosition + new Vector3(3, 0, 1), held));
Check("in the other region it bends and shines", await Until(() => Bends(Seen(again, put.LocalID)) && Shines(Seen(again, put.LocalID))), Say(Seen(again, put.LocalID)));
Bend(again, false, put.LocalID);
Check("made stiff, it is a plain box again, still lit", await Until(() => Seen(again, put.LocalID) is { } p && p.PrimData.PathCurve == PathCurve.Line && Sent(again, put.LocalID, "20") && Shines(p)), Say(Seen(again, put.LocalID)));
again.Objects.SetExtraParamOff(sim, put.LocalID, ExtraParamType.Light);
Check("and the light goes out", await Until(() => Sent(again, put.LocalID, "")), Say(Seen(again, put.LocalID)));

var tree = await Appears(again, () => again.Objects.AddTree(sim, new Vector3(4, 4, 10), Quaternion.Identity,
    again.Self.SimPosition + new Vector3(-4, 0, 0), Tree.Cypress1, UUID.Zero, false));
Check("a tree is planted, of its species and the size asked for", tree.PrimData.PCode == PCode.Tree && tree.TreeSpecies == Tree.Cypress1 && tree.Scale.Z == 10f, Say(tree));
Check("and stands on the ground", Math.Abs(tree.Position.Z - again.Self.SimPosition.Z) < 2f, $"{Say(tree)}; the bot is at {again.Self.SimPosition}");
Check("and is walked through", (tree.Flags & PrimFlags.Phantom) != 0, tree.Flags);
var grass = await Appears(again, () => again.Objects.AddGrass(sim, new Vector3(20, 20, 2), Quaternion.Identity,
    again.Self.SimPosition + new Vector3(-4, 4, 0), Grass.Grass3, UUID.Zero));
Check("grass is planted, of its species", grass.PrimData.PCode == PCode.Grass && grass.PrimData.State == 3 && grass.Scale.X == 20f, Say(grass));
foreach (var id in new[] { put.LocalID, tree.LocalID, grass.LocalID })
    again.Inventory.RequestDeRezToInventory(id, DeRezDestination.AgentInventoryTake, folder, UUID.Random());
Check("all are taken up", await Until(() => new[] { put.LocalID, tree.LocalID, grass.LocalID }.All(id => Seen(again, id) == null)));
await again.Network.LogoutAsync();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;
