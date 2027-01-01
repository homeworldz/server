// Avatars made by scripts: A's script makes one dressed as A is, seats it,
// stands it up and removes it, by InWorldz's functions and by OpenSimulator's,
// while B watches. B's script may not command A's bot. First, what scripts
// are told the two people are called.
//
// bots <login uri> <first.last of A> <first.last of B>
// HOMEWORLDZ_BOT_PASSWORD holds the password of both. For a local grid
// (run-local.sh bots). It takes about half a minute.
using System.Collections.Concurrent;
using System.Text;
using LibreMetaverse;
using LibreMetaverse.Packets;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length != 3 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: bots <login uri> <first.last> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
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
var said = new ConcurrentQueue<string>();
var dressed = new ConcurrentDictionary<UUID, AvatarAppearancePacket>();
async Task<GridClient> Login(string account, int x) {
    var made = new GridClient();
    made.Settings.Agent.SendAppearance = false;
    made.Self.ChatFromSimulator += (_, e) => {
        if (e.Type is ChatType.OwnerSay or ChatType.Debug) { said.Enqueue(e.Message); Console.WriteLine("  script: " + e.Message); }
    };
    var name = account.Split('.', 2);
    if (!await made.Network.LoginAsync(new LoginParams(made, name[0], name[1], pass, "bots-test", "1.0", args[0]) {
            Start = NetworkManager.StartLocation("Welcome", x, 148, 30)
        })) throw new Exception("login: " + made.Network.LoginMessage);
    return made;
}
var a = await Login(args[1], 200);
var b = await Login(args[2], 190);
b.Network.RegisterCallback(PacketType.AvatarAppearance, (_, e) => {
    var p = (AvatarAppearancePacket)e.Packet;
    dressed[p.Sender.ID] = p;
});
await Task.Delay(4000);

async Task<Primitive> Rez(GridClient who, Vector3 at, string script) {
    var sim = who.Network.CurrentSim;
    var before = sim.ObjectsPrimitives.Keys.ToHashSet();
    who.Objects.AddPrim(sim, ObjectManager.BuildBasicShape(PrimType.Box), UUID.Zero, at, new Vector3(1, 1, .5f), Quaternion.Identity);
    Primitive box = null;
    await Until(() => (box = sim.ObjectsPrimitives.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && Math.Abs(p.Position.X - at.X) + Math.Abs(p.Position.Y - at.Y) < 2)) != null);
    if (box == null) throw new Exception("the box did not appear");
    who.Objects.DeselectObject(sim, box.LocalID);
    var item = await who.Inventory.CreateItemAsync(who.Inventory.FindFolderForType(AssetType.LSLText), "Script", "",
        AssetType.LSLText, UUID.Zero, InventoryType.LSL, PermissionMask.All);
    var made = await who.Inventory.RequestUpdateScriptAgentInventoryAsync(Encoding.UTF8.GetBytes(script), item.UUID, true);
    if (!made.uploadSuccess) throw new Exception("script: " + made.uploadStatus);
    item.AssetUUID = made.assetID;
    who.Inventory.CopyScriptToTask(box.LocalID, item, true);
    return box;
}
// The channel's word is the command: each takes what it needs after it.
const string commander = """
    key bot;
    default {
        state_entry() { llListen(7, "", "", ""); llOwnerSay("ready"); }
        changed(integer what) {
            if (what & CHANGED_LINK) llOwnerSay("seat " + (string)llAvatarOnSitTarget() + " name " + llKey2Name(llAvatarOnSitTarget()));
        }
        touch_start(integer n) { llOwnerSay("touched " + llDetectedName(0)); }
        sensor(integer n) { llOwnerSay("sensed " + llDetectedName(0)); }
        no_sensor() { llOwnerSay("sensed nobody"); }
        dataserver(key query, string data) { llOwnerSay("data " + data); }
        listen(integer channel, string name, key id, string line) {
            list words = llParseString2List(line, [" "], []);
            string word = llList2String(words, 0);
            key other = llList2Key(words, 1);
            vector at = llGetPos() + <2.0, 0.0, 1.0>;
            if (word == "names") {
                llOwnerSay("names " + llDumpList2String([name, llKey2Name(id), llGetDisplayName(id), llGetUsername(id),
                    llName2Key(name) == id, llList2String(llGetObjectDetails(id, [OBJECT_NAME]), 0)], "|"));
                llRequestAgentData(id, DATA_NAME);
                llSensor(llKey2Name(id), "", AGENT, 20.0, PI);
            }
            if (word == "sitting") llSitTarget(<0.0, 0.0, 0.6>, ZERO_ROTATION);
            if (word == "bot") { bot = botCreateBot("Testy", "Botson", "", at, BOT_CREATE_DEFAULT); llOwnerSay("bot " + (string)bot); }
            if (word == "again") llOwnerSay("again " + (string)botCreateBot("testy", "botson", "", at, 0));
            if (word == "outfit") llOwnerSay("outfit " + (string)botCreateBot("Other", "Botson", "Sunday best", at, 0));
            if (word == "spaced") llOwnerSay("spaced " + (string)botCreateBot("Testy", "Bot Son", "", at, 0));
            if (word == "card") llOwnerSay("card " + (string)osNpcCreate("Testy", "Npc", at, "no such card"));
            if (word == "npc") { bot = osNpcCreate("Nell", "P. C.", at, llGetOwner()); osNpcSit(bot, llGetKey(), OS_NPC_SIT_NOW); llOwnerSay("npc " + (string)bot); }
            if (word == "sit") botSitObject(bot, llGetKey());
            if (word == "stand") botStandUp(bot);
            if (word == "remove") botRemoveBot(bot);
            if (word == "osremove") osNpcRemove(bot);
            if (word == "steal") { botSitObject(other, llGetKey()); botRemoveBot(other); osNpcRemove(other); llOwnerSay("stolen"); }
        }
    }
    """;
var box = await Rez(a, a.Self.SimPosition + new Vector3(3, 0, 1), commander);
Check("the script starts", await Until(() => said.Contains("ready")), string.Join("|", said));
async Task<string> Ask(GridClient who, string command, string answer) {
    said.Clear();
    who.Self.Chat(command, 7, ChatType.Normal);
    await Until(() => said.Any(line => line.StartsWith(answer)));
    return said.FirstOrDefault(line => line.StartsWith(answer))?[answer.Length..].Trim();
}
async Task Tell(GridClient who, string command) { said.Clear(); who.Self.Chat(command, 7, ChatType.Normal); await Task.Delay(1500); }
Avatar Seen(UUID id) => b.Network.CurrentSim.ObjectsAvatars.Values.FirstOrDefault(p => p.ID == id);
string Say(Avatar p) => p == null ? "nobody" : $"{p.FirstName}/{p.LastName} on {p.ParentID} at {p.Position}";

var full = System.Globalization.CultureInfo.InvariantCulture.TextInfo.ToTitleCase(args[1].Replace('.', ' '));
var names = await Ask(a, "names", "names ");
Check("a script is told a person's name, not their key", names == $"{full}|{full}|{full}|{args[1]}|1|{full}", names);
Check("by the dataserver too", await Until(() => said.Contains("data " + full)), string.Join("|", said));
Check("and by a sensor that looks for the name", await Until(() => said.Contains("sensed " + full)), string.Join("|", said));
said.Clear();
a.Self.Touch(box.LocalID);
Check("and by a touch", await Until(() => said.Contains("touched " + full)), string.Join("|", said));

await Tell(a, "sitting");
UUID.TryParse(await Ask(a, "bot", "bot "), out var bot);
Check("botCreateBot answers with a key", bot != UUID.Zero);
Check("the other viewer sees it, by its name", await Until(() => Seen(bot) is { FirstName: "Testy", LastName: "Botson" }), Say(Seen(bot)));
Check("and dressed", await Until(() => dressed.TryGetValue(bot, out var look) && look.VisualParam.Length >= 218 && look.ObjectData.TextureEntry.Length > 100, 25));
var named = "";
b.Avatars.UUIDNameReply += (_, e) => { if (e.Names.TryGetValue(bot, out var name)) named = name; };
b.Avatars.RequestAvatarName(bot);
Check("and is told its name when it asks", await Until(() => named == "Testy Botson"), named);
Check("a name in use is refused", await Ask(a, "again", "again") == UUID.Zero.ToString());
Check("an outfit nobody saved is refused", await Ask(a, "outfit", "outfit") == UUID.Zero.ToString());
Check("and a last name with a space", await Ask(a, "spaced", "spaced") == UUID.Zero.ToString());
var seat = await Ask(a, "sit", "seat");
Check("it sits, and the seat's script is told who", seat == $"{bot} name Testy Botson", seat);
Check("the other viewer sees it seated", await Until(() => Seen(bot)?.ParentID == box.LocalID), Say(Seen(bot)));
var theirs = await Rez(b, b.Self.SimPosition + new Vector3(-3, 0, 1), commander.Replace("llListen(7", "llListen(8").Replace("\"ready\"", "\"other ready\""));
Check("the other's script starts", await Until(() => said.Contains("other ready")));
said.Clear();
b.Self.Chat("steal " + bot, 8, ChatType.Normal);
await Until(() => said.Contains("stolen"), 15);
await Task.Delay(1000);
Check("someone else's script does not move or remove it", said.Contains("stolen") && Seen(bot)?.ParentID == box.LocalID, Say(Seen(bot)));
await Tell(a, "stand");
Check("it stands up", await Until(() => Seen(bot) is { ParentID: 0 }), Say(Seen(bot)));
await Tell(a, "remove");
Check("and is removed", await Until(() => Seen(bot) == null), Say(Seen(bot)));

Check("osNpcCreate refuses a card that is not there", await Ask(a, "card", "card") == UUID.Zero.ToString());
UUID.TryParse(await Ask(a, "npc", "npc "), out var npc);
Check("osNpcCreate makes one, with spaces in its last name, seated as it is made",
    npc != UUID.Zero && await Until(() => Seen(npc) is { FirstName: "Nell", LastName: "P. C." } p && p.ParentID == box.LocalID), Say(Seen(npc)));
await Tell(a, "osremove");
Check("osNpcRemove removes it", await Until(() => Seen(npc) == null), Say(Seen(npc)));
await a.Network.LogoutAsync();
await b.Network.LogoutAsync();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;
