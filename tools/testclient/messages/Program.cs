// Scripts in two regions message each other by name (ADR 0041): one bot rezzes
// them, and hears what they say to their owner.
//
// messages <login uri> <first.last> [ignored]
// HOMEWORLDZ_BOT_PASSWORD holds the password. The grid needs regions named
// Welcome and Sandbox, with Sandbox to the east of Welcome.
using System.Collections.Concurrent;
using System.Text;
using LibreMetaverse;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length < 2 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: messages <login uri> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
    return 2;
}
int bad = 0;
var heard = new ConcurrentQueue<string>();
var c = new GridClient();
c.Settings.Agent.MultipleSims = false;
c.Self.ChatFromSimulator += (_, e) => {
    if (e.Type == ChatType.OwnerSay) heard.Enqueue(e.Message);
};

// The boxes delete themselves, so a run leaves nothing standing.
const string holder = """
    default {
        timer() { llDie(); }
        state_entry() {
            llSetTimerEvent(180.0);
            llOwnerSay("register " + (string)hwRegisterName("Door", HW_SCOPE_GRID));
            llOwnerSay("near " + (string)hwRegisterName("Bell", HW_SCOPE_NEARBY));
        }
        changed(integer what) {
            if (what & CHANGED_REGION) llOwnerSay("again " + (string)hwRegisterName("Door", HW_SCOPE_GRID));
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
            integer result = hwMessageName(llGetOwner(), "Door", HW_SCOPE_GRID, "pong");
            llOwnerSay("sent " + (string)result);
            llOwnerSay("key " + (string)hwGetRegistrationKey(llGetOwner(), "Door", HW_SCOPE_GRID));
            result = hwMessageName(llGetOwner(), "Bell", HW_SCOPE_NEARBY, "ring");
            llOwnerSay("rang " + (string)result);
        }
        object_message(key region, key object, key script, key owner, string message) {
            llOwnerSay(message);
        }
    }
    """;

var name = args[1].Split('.', 2);
var login = new LoginParams(c, name[0], name[1], pass, "messages-test", "1.0", args[0]) {
    Start = NetworkManager.StartLocation("Welcome", 236, 128, 30)
};
if (!await c.Network.LoginAsync(login)) { Console.WriteLine("FAIL login: " + c.Network.LoginMessage); return 2; }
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
async Task<Primitive> Rez(float east, string source) {
    var sim = c.Network.CurrentSim;
    var at = c.Self.SimPosition + new Vector3(east, 3, 1);
    var before = sim.ObjectsPrimitives.Keys.ToHashSet();
    c.Objects.AddPrim(sim, ObjectManager.BuildBasicShape(PrimType.Box), UUID.Zero, at, new Vector3(0.5f, 0.5f, 0.5f), Quaternion.Identity);
    Primitive box = null;
    await Until(() => (box = sim.ObjectsPrimitives.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && Vector3.Distance(p.Position, at) < 4)) != null);
    if (box == null) throw new Exception("the box did not appear");
    c.Objects.DeselectObject(sim, box.LocalID);
    var item = await c.Inventory.CreateItemAsync(c.Inventory.FindFolderForType(AssetType.LSLText), "Script", "",
        AssetType.LSLText, UUID.Zero, InventoryType.LSL, PermissionMask.All);
    var made = await c.Inventory.RequestUpdateScriptAgentInventoryAsync(Encoding.UTF8.GetBytes(source), item.UUID, true);
    if (!made.uploadSuccess) throw new Exception("script: " + made.uploadStatus);
    item.AssetUUID = made.assetID;
    c.Inventory.CopyScriptToTask(box.LocalID, item, true);
    return box;
}

async Task Touch(Primitive box) {
    c.Self.Touch(box.LocalID);
    await Task.CompletedTask;
}

async Task Go(string region) {
    for (int i = 0; i < 3 && c.Network.CurrentSim.Name != region; i++)
        await c.Self.TeleportAsync(region, new Vector3(region == "Welcome" ? 236 : 40, 128, 30));
    if (c.Network.CurrentSim.Name != region) throw new Exception("could not reach " + region);
    await Task.Delay(3000);
}

try {
    Primitive door = null, near = null, far = null;
    await Step("a name is registered with the grid", async () => door = await Rez(8, holder), "register 0", "near 0");
    near = await Rez(3, sender);
    await Task.Delay(1500);
    string key = "key " + door.ID;
    await Step("sent within the region", () => Touch(near), "sent 0", key, $"pong from Welcome {me}", "rang 0", $"ring from Welcome {me}");
    await Go("Sandbox");
    far = await Rez(3, sender);
    await Task.Delay(1500);
    await Step("sent and answered across regions, with the owner", () => Touch(far), "sent 0", key, $"pong from Welcome {me}", "rang 0", $"ring from Welcome {me}");
    await Step("a name in use elsewhere is refused, but not a nearby one", async () => await Rez(6, holder), "register -5", "near 0");
    await Go("Welcome");
    var sim = c.Network.CurrentSim;
    // The bot stays, and drags the object over the border.
    door = sim.ObjectsPrimitives.Values.First(p => p.ID == door.ID);
    c.Objects.SelectObject(sim, door.LocalID);
    for (float x = 250; x < 262; x += 2) {
        c.Objects.SetPosition(sim, door.LocalID, new Vector3(x, 131, door.Position.Z));
        await Task.Delay(300);
    }
    await Task.Delay(3000);
    near = sim.ObjectsPrimitives.Values.First(p => p.ID == near.ID);
    await Step("its name goes with it", () => Touch(near), "sent 0", key, $"pong from Sandbox {me}", "rang 0", $"ring from Sandbox {me}");
} catch (Exception e) {
    Console.WriteLine("FAIL " + e.Message + "  heard: " + string.Join(" | ", heard));
    bad++;
}
c.Network.Logout();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;
