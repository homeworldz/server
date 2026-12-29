// Scripts in two regions message each other by name (ADR 0041): one bot rezzes
// them, and hears what they say to their owner.
//
// messages <login uri> <first.last> [first.last]
// The second account, which must never have been in Sandbox, is for the check
// that the grid does not vouch for an owner it has not seen in a region.
// HOMEWORLDZ_BOT_PASSWORD holds the password. The grid needs regions named
// Welcome and Sandbox, with Sandbox to the east of Welcome.
using System.Collections.Concurrent;
using System.Text;
using LibreMetaverse;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length < 2 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: messages <login uri> <first.last> [first.last], with HOMEWORLDZ_BOT_PASSWORD set");
    return 2;
}
int bad = 0;
// Ends every name, so that boxes left by an earlier run do not have them.
string run = Guid.NewGuid().ToString("N")[..8];
InventoryItem wearing = null;
var heard = new ConcurrentQueue<string>();
var bot = new GridClient();
var c = bot;
c.Settings.Agent.MultipleSims = false;
// Otherwise the library takes off and puts back what is worn after every
// arrival, which Firestorm does not, and what the region carried is lost.
c.Settings.Agent.SendAppearance = false;
c.Self.ChatFromSimulator += (_, e) => {
    if (e.Type == ChatType.OwnerSay) heard.Enqueue(e.Message);
};

// The boxes delete themselves, so a run leaves nothing standing.
const string holder = """
    default {
        timer() { llDie(); }
        state_entry() {
            llSetTimerEvent(180.0);
            llOwnerSay("register " + (string)hwRegisterName("Door RUN", HW_SCOPE_GRID));
            llOwnerSay("near " + (string)hwRegisterName("Bell RUN", HW_SCOPE_NEARBY));
        }
        changed(integer what) {
            if (what & CHANGED_REGION) llOwnerSay("again " + (string)hwRegisterName("Door RUN", HW_SCOPE_GRID));
        }
        object_message(key region, key object, key script, key owner, string message) {
            hwMessageRemoteObject(region, object, script, message + " from " + llGetRegionName() + " " + (string)owner);
        }
    }
    """;
const string sender = """
    default {
        state_entry() { llSetTimerEvent(180.0); }
        timer() { llDie(); }
        touch_start(integer n) {
            integer result = hwMessageName(llGetOwner(), "Door RUN", HW_SCOPE_GRID, "pong");
            llOwnerSay("sent " + (string)result);
            llOwnerSay("key " + (string)hwGetRegistrationKey(llGetOwner(), "Door RUN", HW_SCOPE_GRID));
            result = hwMessageName(llGetOwner(), "Bell RUN", HW_SCOPE_NEARBY, "ring");
            llOwnerSay("rang " + (string)result);
        }
        object_message(key region, key object, key script, key owner, string message) {
            llOwnerSay(message);
        }
    }
    """;

// Worn, and says who called it and where that found it.
const string worn = """
    register() {
        llOwnerSay("bag " + (string)hwRegisterName("Bag RUN", HW_SCOPE_GRID) + " " + (string)hwRegisterName("Bag RUN", HW_SCOPE_NEARBY));
    }
    default {
        state_entry() { register(); }
        on_rez(integer n) { register(); }
        object_message(key region, key object, key script, key owner, string message) {
            llOwnerSay(message + " in " + llGetRegionName());
        }
    }
    """;
const string heir = """
    default {
        state_entry() {
            llSetTimerEvent(60.0);
            llOwnerSay("heir " + (string)hwRegisterName("Bag RUN", HW_SCOPE_GRID));
        }
        timer() { llDie(); }
    }
    """;
const string caller = """
    integer count;
    default {
        state_entry() { llSetTimerEvent(3.0); }
        timer() {
            if (++count > 60) llDie();
            hwMessageName(llGetOwner(), "Bag RUN", HW_SCOPE_GRID, "grid call from " + llGetRegionName());
            hwMessageName(llGetOwner(), "Bag RUN", HW_SCOPE_NEARBY, "near call from " + llGetRegionName());
        }
    }
    """;
const string ear = """
    default {
        state_entry() {
            llSetTimerEvent(180.0);
            llOwnerSay("ear " + (string)hwRegisterName("Ear RUN", HW_SCOPE_GRID));
        }
        timer() { llDie(); }
        object_message(key region, key object, key script, key owner, string message) {
            llOwnerSay(message + " by " + (string)owner);
        }
    }
    """;
const string knocker = """
    integer count;
    default {
        state_entry() { llSetTimerEvent(2.0); }
        timer() {
            if (++count > 60) llDie();
            hwMessageName("OWNER", "Ear RUN", HW_SCOPE_GRID, "knock from " + llGetRegionName());
        }
    }
    """;

async Task<bool> Login(GridClient who, string account, int y) {
    var name = account.Split('.', 2);
    var login = new LoginParams(who, name[0], name[1], pass, "messages-test", "1.0", args[0]) {
        Start = NetworkManager.StartLocation("Welcome", 236, y, 30)
    };
    if (await who.Network.LoginAsync(login)) return true;
    Console.WriteLine("FAIL login: " + who.Network.LoginMessage);
    return false;
}
if (!await Login(c, args[1], 128)) return 2;
string me = c.Self.AgentID.ToString();
await Task.Delay(4000);

async Task<bool> Until(Func<bool> done, int seconds = 12) {
    for (int i = 0; i < seconds * 10 && !done(); i++) await Task.Delay(100);
    return done();
}

// Does something and waits until every line is heard. The lines before it are
// forgotten.
async Task Step(string what, Func<Task> act, params string[] want) {
    heard.Clear();
    await act();
    bool ok = await Until(() => want.All(heard.Contains));
    Console.WriteLine(ok ? $"PASS {what}" : $"FAIL {what}  heard: {string.Join(" | ", heard)}");
    if (!ok) bad++;
}

// Rezzes a box with a script in it, a little way from the bot.
async Task<Primitive> Rez(float east, string source, GridClient by = null, float north = 3) {
    var c = by ?? bot;
    var sim = c.Network.CurrentSim;
    var at = c.Self.SimPosition + new Vector3(east, north, 1);
    var before = sim.ObjectsPrimitives.Keys.ToHashSet();
    c.Objects.AddPrim(sim, ObjectManager.BuildBasicShape(PrimType.Box), UUID.Zero, at, new Vector3(0.5f, 0.5f, 0.5f), Quaternion.Identity);
    Primitive box = null;
    // It is put on the ground, which may be well below a bot still falling.
    await Until(() => (box = sim.ObjectsPrimitives.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && Math.Abs(p.Position.X - at.X) < 4 && Math.Abs(p.Position.Y - at.Y) < 4)) != null);
    if (box == null) throw new Exception($"the box did not appear at {at}");
    c.Objects.DeselectObject(sim, box.LocalID);
    var item = await c.Inventory.CreateItemAsync(c.Inventory.FindFolderForType(AssetType.LSLText), "Script", "",
        AssetType.LSLText, UUID.Zero, InventoryType.LSL, PermissionMask.All);
    var made = await c.Inventory.RequestUpdateScriptAgentInventoryAsync(Encoding.UTF8.GetBytes(source.Replace("RUN", run)), item.UUID, true);
    if (!made.uploadSuccess) throw new Exception("script: " + made.uploadStatus);
    item.AssetUUID = made.assetID;
    c.Inventory.CopyScriptToTask(box.LocalID, item, true);
    return box;
}

async Task Touch(Primitive box) {
    c.Self.Touch(box.LocalID);
    await Task.CompletedTask;
}

// Drags one of a bot's boxes over the border into Sandbox while the bot stays.
async Task Drag(GridClient by, Primitive box) {
    var sim = by.Network.CurrentSim;
    box = sim.ObjectsPrimitives.Values.First(p => p.ID == box.ID);
    by.Objects.SelectObject(sim, box.LocalID);
    for (float x = 250; x < 262; x += 2) {
        by.Objects.SetPosition(sim, box.LocalID, new Vector3(x, box.Position.Y, box.Position.Z));
        await Task.Delay(300);
    }
}

// Takes a box into inventory and wears it from there.
async Task Wear(Primitive box) {
    string label = "Bag " + box.ID;
    c.Objects.SetName(c.Network.CurrentSim, box.LocalID, label);
    await Task.Delay(1000);
    var folder = c.Inventory.FindFolderForType(AssetType.Object);
    c.Inventory.RequestDeRezToInventory(box.LocalID, DeRezDestination.AgentInventoryTake, folder, UUID.Random());
    for (int i = 0; i < 10; i++) {
        await Task.Delay(1000);
        var item = (await c.Inventory.FolderContentsAsync(folder, c.Self.AgentID, false, true, InventorySortOrder.ByName))
            ?.OfType<InventoryItem>().FirstOrDefault(entry => entry.Name == label);
        if (item == null) continue;
        wearing = item;
        c.Appearance.Attach(item, AttachmentPoint.Spine, false);
        return;
    }
    throw new Exception("the box did not reach inventory");
}

// Walks east until the bot is in another region.
async Task Walk(string region) {
    var move = c.Self.Movement;
    move.TurnToward(new Vector3(300, c.Self.SimPosition.Y, c.Self.SimPosition.Z));
    move.AtPos = true;
    bool there = await Until(() => { move.SendUpdate(); return c.Network.CurrentSim.Name == region; }, 25);
    move.AtPos = false;
    move.SendUpdate(true);
    if (!there) throw new Exception($"did not walk to {region}, stopped at {c.Self.SimPosition} in {c.Network.CurrentSim.Name}");
}

async Task Go(string region, float x = 0) {
    if (x == 0) x = region == "Welcome" ? 236 : 40;
    await c.Self.TeleportAsync(region, new Vector3(x, 128, 30));
    if (c.Network.CurrentSim.Name != region) throw new Exception("could not reach " + region);
    if (!await Until(() => Math.Abs(c.Self.SimPosition.X - x) < 2)) {
        Console.WriteLine($"FAIL asked for {x} in {region}, put at {c.Self.SimPosition}");
        bad++;
    }
    await Task.Delay(3000);
}

try {
    Primitive door = null, near = null, far = null;
    await Step("a name is registered with the grid", async () => door = await Rez(8, holder), "register 0", "near 0");
    near = await Rez(3, sender);
    await Task.Delay(1500);
    string key = "key " + door.ID;
    await Step("sent within the region", () => Touch(near), "sent 0", key, $"pong from Welcome {me}", "rang 0", $"ring from Welcome {me}");
    // An event poll nobody reads, as a viewer leaves behind when it is given a
    // new seed. A region answers a poll within 20 seconds, so the bot's own
    // comes round again and is the newer. The teleport must reach that one.
    _ = new HttpClient().PostAsync(c.Network.CurrentSim.Caps.CapabilityURI("EventQueueGet"),
        new StringContent("<llsd><map><key>done</key><boolean>0</boolean></map></llsd>", Encoding.UTF8, "application/llsd+xml"));
    await Task.Delay(19000);
    await Go("Sandbox");
    far = await Rez(3, sender);
    await Task.Delay(1500);
    await Step("sent and answered across regions, with the owner", () => Touch(far), "sent 0", key, $"pong from Welcome {me}", "rang 0", $"ring from Welcome {me}");
    await Step("a name in use elsewhere is refused, but not a nearby one", async () => await Rez(6, holder), "register -5", "near 0");
    await Rez(9, caller);
    await Go("Welcome");
    var sim = c.Network.CurrentSim;
    await Drag(c, door);
    await Task.Delay(3000);
    near = sim.ObjectsPrimitives.Values.First(p => p.ID == near.ID);
    await Step("its name goes with it", () => Touch(near), "sent 0", key, $"pong from Sandbox {me}", "rang 0", $"ring from Sandbox {me}");

    await Rez(5, caller);
    string[] calls = ["grid call from Welcome in ", "near call from Welcome in ", "grid call from Sandbox in ", "near call from Sandbox in "];
    string[] In(string region) => calls.Select(call => call + region).ToArray();
    var bag = await Rez(1, worn);
    await Task.Delay(1500);
    await Step("a worn object registers", () => Wear(bag), ["bag 0 0", .. In("Welcome")]);
    // It is not told to register again after this.
    await Step("its names go with its wearer by teleport", () => Go("Sandbox"), In("Sandbox"));
    // Soon enough that Welcome has not yet noticed it gone, and to another spot.
    await Step("and straight back", () => Go("Welcome", 226), In("Welcome"));
    await Step("its names go with its wearer on foot", () => Walk("Sandbox"), In("Sandbox"));
    if (heard.Any(line => line.StartsWith("bag"))) { Console.WriteLine("FAIL it registered again"); bad++; }

    // Taken off as soon as it arrives, it lets go of its names there, even
    // though its wearer has only just left the other region.
    if (!await c.Self.TeleportAsync("Welcome", new Vector3(236, 128, 30))) throw new Exception("could not reach Welcome");
    await Task.Delay(500);
    c.Appearance.Detach(wearing);
    // Boxes go beside the bot, once it knows where that is.
    await Until(() => c.Self.SimPosition.X > 200);
    await Task.Delay(500);
    await Step("names let go on arrival are free", () => Rez(7, heir), "heir 0");

    if (args.Length > 2) {
        await Go("Welcome");
        var other = new GridClient();
        other.Settings.Agent.MultipleSims = false;
        other.Settings.Agent.SendAppearance = false;
        if (!await Login(other, args[2], 118)) return 2;
        await Task.Delay(4000);
        string them = other.Self.AgentID.ToString();
        await Step("the listener registers", () => Rez(5, ear, null, -3), "ear 0");
        Primitive visitor = null;
        await Step("an owner who came here is named", async () => visitor = await Rez(8, knocker.Replace("OWNER", me), other),
            $"knock from Welcome by {them}");
        await Step("an owner never seen there is not", () => Drag(other, visitor), $"knock from Sandbox by {UUID.Zero}");
        if (heard.Contains($"knock from Sandbox by {them}")) { Console.WriteLine("FAIL the grid vouched for them"); bad++; }
        other.Network.Logout();
    } else {
        Console.WriteLine("SKIP an owner never seen there: no second account given");
    }
} catch (Exception e) {
    Console.WriteLine("FAIL " + e.Message + "  heard: " + string.Join(" | ", heard));
    bad++;
}
if (wearing != null) {
    c.Appearance.Detach(wearing);
    await Task.Delay(2000);
    await c.Inventory.RemoveItemAsync(wearing.UUID);
}
c.Network.Logout();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;
