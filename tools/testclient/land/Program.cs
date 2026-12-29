// What land allows a visitor: B goes about Sandbox while A, who owns it, changes
// the rules of a plot in its south-west corner and then of the estate.
//
// land <login uri> <first.last of A> <first.last of B>
// HOMEWORLDZ_BOT_PASSWORD holds the password of both. A must own the regions
// Welcome and Sandbox and both must be new, so this is for a local grid
// (run-local.sh land). It takes about two minutes, most of them auto-return's.
using System.Collections.Concurrent;
using System.Text;
using LibreMetaverse;
using LibreMetaverse.Packets;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length != 3 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: land <login uri> <first.last> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
    return 2;
}
int bad = 0;
void Check(string what, bool ok, object saw = null) {
    Console.WriteLine(ok ? $"PASS {what}" : $"FAIL {what}  saw: {saw}");
    if (!ok) bad++;
}
async Task<bool> Until(Func<bool> done, double seconds = 10) {
    for (int i = 0; i < seconds * 10 && !done(); i++) await Task.Delay(100);
    return done();
}

GridClient Client() {
    var made = new GridClient();
    made.Settings.Agent.MultipleSims = false;
    made.Settings.Agent.SendAppearance = false;
    return made;
}
async Task<bool> Login(GridClient who, string account, float x) {
    var name = account.Split('.', 2);
    return await who.Network.LoginAsync(new LoginParams(who, name[0], name[1], pass, "land-test", "1.0", args[0]) {
        Start = NetworkManager.StartLocation("Sandbox", (int)x, 40, 30)
    });
}

var a = Client();
var b = Client();
int ticks = 0;
void Hear(GridClient who) => who.Self.ChatFromSimulator += (_, e) => { if (e.Type == ChatType.OwnerSay && e.Message == "tick") ticks++; };
Hear(b);
if (!await Login(a, args[1], 100) || !await Login(b, args[2], 80)) {
    Console.WriteLine($"FAIL login: {a.Network.LoginMessage} {b.Network.LoginMessage}");
    return 2;
}
await Task.Delay(4000);
UUID B = b.Self.AgentID;
Simulator sandbox = a.Network.CurrentSim;

async Task<Parcel> ParcelAt(float x, float y) {
    Parcel found = null;
    void Got(object _, ParcelPropertiesEventArgs e) { if (e.SequenceID == 7) found = e.Parcel; }
    a.Parcels.ParcelProperties += Got;
    a.Parcels.RequestParcelProperties(sandbox, y, x, y, x, 7, false);
    await Until(() => found != null);
    a.Parcels.ParcelProperties -= Got;
    return found ?? throw new Exception($"no parcel at {x},{y}");
}
async Task Set(Parcel land, ParcelFlags flags) {
    land.Flags = flags;
    land.Update(a, sandbox, false);
    await Task.Delay(1500);
}
async Task Ban(Parcel land, bool banned) {
    a.Network.SendPacket(new ParcelAccessListUpdatePacket {
        AgentData = { AgentID = a.Self.AgentID, SessionID = a.Self.SessionID },
        Data = { Flags = 2, LocalID = land.LocalID, TransactionID = UUID.Random(), SequenceID = 1, Sections = 1 },
        List = banned ? [new ParcelAccessListUpdatePacket.ListBlock { ID = B, Time = 0, Flags = 2 }] : []
    });
    await Task.Delay(1500);
}
async Task<(bool there, string said)> Go(string region, float x) {
    string said = "";
    void Progress(object _, TeleportEventArgs e) { if (!string.IsNullOrEmpty(e.Message)) said = e.Message; }
    b.Self.TeleportProgress += Progress;
    await b.Self.TeleportAsync(region, new Vector3(x, 40, 30));
    bool there = await Until(() => b.Network.CurrentSim?.Name == region && Math.Abs(b.Self.SimPosition.X - x) < 3, 5);
    b.Self.TeleportProgress -= Progress;
    await Task.Delay(1500);
    return (there, said);
}

const string ticker = "default { state_entry() { llSetTimerEvent(0.5); } timer() { llOwnerSay(\"tick\"); } }";
async Task<Primitive> Rez(float east) {
    var sim = b.Network.CurrentSim;
    var at = b.Self.SimPosition + new Vector3(east, 3, 1);
    var before = sim.ObjectsPrimitives.Keys.ToHashSet();
    b.Objects.AddPrim(sim, ObjectManager.BuildBasicShape(PrimType.Box), UUID.Zero, at, new Vector3(0.5f, 0.5f, 0.5f), Quaternion.Identity);
    Primitive box = null;
    await Until(() => (box = sim.ObjectsPrimitives.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && Math.Abs(p.Position.X - at.X) < 4 && Math.Abs(p.Position.Y - at.Y) < 4)) != null);
    if (box == null) throw new Exception($"the box did not appear at {at}");
    b.Objects.DeselectObject(sim, box.LocalID);
    var item = await b.Inventory.CreateItemAsync(b.Inventory.FindFolderForType(AssetType.LSLText), "Script", "",
        AssetType.LSLText, UUID.Zero, InventoryType.LSL, PermissionMask.All);
    var made = await b.Inventory.RequestUpdateScriptAgentInventoryAsync(Encoding.UTF8.GetBytes(ticker), item.UUID, true);
    if (!made.uploadSuccess) throw new Exception("script: " + made.uploadStatus);
    item.AssetUUID = made.assetID;
    b.Inventory.CopyScriptToTask(box.LocalID, item, true);
    return box;
}
// Where the region has a box, as A sees it.
float X(UUID box) => sandbox.ObjectsPrimitives.Values.FirstOrDefault(p => p.ID == box)?.Position.X ?? -1;
async Task Drag(Primitive box, float x) {
    var sim = b.Network.CurrentSim;
    b.Objects.SelectObject(sim, box.LocalID);
    b.Objects.SetPosition(sim, box.LocalID, new Vector3(x, box.Position.Y, box.Position.Z));
    b.Objects.DeselectObject(sim, box.LocalID);
    await Task.Delay(2500);
}
// Takes a box into inventory and wears it from there.
async Task Wear(Primitive box) {
    string label = "Worn " + box.ID;
    b.Objects.SetName(b.Network.CurrentSim, box.LocalID, label);
    await Task.Delay(1000);
    var folder = b.Inventory.FindFolderForType(AssetType.Object);
    b.Inventory.RequestDeRezToInventory(box.LocalID, DeRezDestination.AgentInventoryTake, folder, UUID.Random());
    for (int i = 0; i < 10; i++) {
        await Task.Delay(1000);
        var item = (await b.Inventory.FolderContentsAsync(folder, b.Self.AgentID, false, true, InventorySortOrder.ByName))
            ?.OfType<InventoryItem>().FirstOrDefault(entry => entry.Name == label);
        if (item == null) continue;
        b.Appearance.Attach(item, AttachmentPoint.Spine, false);
        return;
    }
    throw new Exception("the box did not reach inventory");
}
async Task<bool> Ticking() {
    int before = ticks;
    await Task.Delay(2500);
    return ticks > before;
}
async Task<float> Climb() {
    float from = b.Self.SimPosition.Z;
    b.Self.Movement.Fly = true;
    b.Self.Movement.UpPos = true;
    b.Self.Movement.SendUpdate(true);
    await Task.Delay(2500);
    float gained = b.Self.SimPosition.Z - from;
    b.Self.Movement.UpPos = false;
    b.Self.Movement.Fly = false;
    b.Self.Movement.SendUpdate(true);
    await Task.Delay(2500);
    return gained;
}

try {
    a.Parcels.ParcelSubdivide(sandbox, 0, 0, 64, 64);
    await Task.Delay(2000);
    var plot = await ParcelAt(32, 32);
    var rest = await ParcelAt(120, 120);
    Check("the plot is a parcel of its own", plot.LocalID != rest.LocalID);
    var usual = plot.Flags;

    var box = await Rez(2);
    Check("a visitor's script runs", await Until(() => ticks > 0));
    await Set(plot, usual & ~ParcelFlags.AllowOtherScripts);
    await Drag(box, 50);
    Check("the box is on the plot", Math.Abs(X(box.ID) - 50) < 1, X(box.ID));
    Check("its script stops where scripts may not run", !await Ticking());
    await Drag(box, 80);
    Check("and goes on where they may", await Ticking());
    await Set(plot, usual & ~ParcelFlags.AllowAPrimitiveEntry);
    await Drag(box, 50);
    Check("the plot lets no object in", Math.Abs(X(box.ID) - 80) < 1, X(box.ID));

    rest.OtherCleanTime = 1;
    rest.UpdateOtherCleanTime(sandbox);

    float rose = await Climb();
    Check("a visitor flies", rose > 3, rose);
    await Set(plot, usual & ~ParcelFlags.AllowFly);
    Check("a visitor reaches the plot", (await Go("Sandbox", 40)).there, b.Self.SimPosition);
    rose = await Climb();
    Check("but may not fly there", rose < 3, rose);

    await Go("Welcome", 128);
    await Set(plot, usual | ParcelFlags.UseBanList);
    await Ban(plot, true);
    var (there, said) = await Go("Sandbox", 40);
    Check("banned from the plot, B is not let in from another region", !there && b.Network.CurrentSim.Name == "Welcome", b.Network.CurrentSim.Name);
    Check("and is told why", said.Contains("not allowed"), said);
    Check("the rest of the region lets B in", (await Go("Sandbox", 80)).there, b.Self.SimPosition);
    await Ban(plot, false);
    await Set(plot, usual);

    var worn = await Rez(4);
    await Task.Delay(1500);
    await Wear(worn);
    bool on = await Until(() => b.Network.CurrentSim.ObjectsPrimitives.Values.Any(p => p.ParentID == b.Self.LocalID));
    Check("B wears a box", on);
    // Returned within two minutes of its rule, and the worn one no later.
    Check("a visitor's object is returned", await Until(() => X(box.ID) < 0, 120), X(box.ID));
    Check("what a visitor wears is not", b.Network.CurrentSim.ObjectsPrimitives.Values.Any(p => p.ParentID == b.Self.LocalID));

    bool gone = false;
    b.Network.Disconnected += (_, _) => gone = true;
    a.Estate.BanUser(B, false);
    Check("banned from the estate, B is logged out", await Until(() => gone, 40));
    var again = Client();
    Check("and may not log in", !await Login(again, args[2], 80), "logged in");
    a.Estate.UnbanUser(B, false);
    await Task.Delay(2000);
    again = Client();
    bool back = await Login(again, args[2], 80);
    Check("until the ban is lifted", back, again.Network.LoginMessage);
    if (back) again.Network.Logout();
} catch (Exception e) {
    Console.WriteLine("FAIL " + e.Message);
    bad++;
}
a.Network.Logout();
if (b.Network.Connected) b.Network.Logout();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;
