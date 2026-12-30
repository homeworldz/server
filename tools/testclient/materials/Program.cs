// A normal map set in one region is still there in the next: A gives a box one in
// Welcome, where B must see it at once, takes the box, puts it down in Sandbox,
// and asks there what it is.
//
// materials <login uri> <first.last of A> <first.last of B>
// HOMEWORLDZ_BOT_PASSWORD holds the password of both. For a local grid
// (run-local.sh materials). It takes about half a minute.
using System.IO.Compression;
using System.Text;
using LibreMetaverse;
using LibreMetaverse.StructuredData;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length != 3 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: materials <login uri> <first.last> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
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
    if (!await made.Network.LoginAsync(new LoginParams(made, name[0], name[1], pass, "materials-test", "1.0", args[0]) {
            Start = NetworkManager.StartLocation(region, 200, 148, 30)
        })) throw new Exception("login: " + made.Network.LoginMessage);
    if (!await Until(() => made.Network.CurrentSim?.Caps?.CapabilityURI("RenderMaterials") != null))
        throw new Exception("no materials capability in " + region);
    await Task.Delay(2000);
    return made;
}
using var web = new HttpClient();
// Both ways, what is said is LLSD, zipped, in LLSD.
async Task<OSD> Materials(GridClient who, HttpMethod method, OSD said) {
    using var packed = new MemoryStream();
    using (var zip = new ZLibStream(packed, CompressionLevel.Optimal, true)) zip.Write(OSDParser.SerializeLLSDBinary(said, false));
    var body = OSDParser.SerializeLLSDXmlString(new OSDMap { ["Zipped"] = OSD.FromBinary(packed.ToArray()) });
    var reply = await web.SendAsync(new HttpRequestMessage(method, who.Network.CurrentSim.Caps.CapabilityURI("RenderMaterials")) {
        Content = new StringContent(body, Encoding.UTF8, "application/llsd+xml") });
    var answer = (OSDMap)OSDParser.DeserializeLLSDXml(await reply.Content.ReadAsStringAsync());
    using var unzip = new ZLibStream(new MemoryStream(answer["Zipped"].AsBinary()), CompressionMode.Decompress);
    using var plain = new MemoryStream();
    unzip.CopyTo(plain);
    return OSDParser.DeserializeLLSDBinary(plain.ToArray());
}
async Task<Primitive> Appears(GridClient who, Action make) {
    var all = who.Network.CurrentSim.ObjectsPrimitives;
    var before = all.Keys.ToHashSet();
    make();
    Primitive box = null;
    await Until(() => (box = all.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && p.OwnerID == who.Self.AgentID)) != null
                      || (box = all.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && Vector3.Distance(p.Position, who.Self.SimPosition) < 8)) != null);
    return box ?? throw new Exception("no box appeared in " + who.Network.CurrentSim.Name);
}
UUID On(Primitive box, uint face) => box.Textures?.GetFace(face)?.MaterialID ?? UUID.Zero;

// A definition of its own each run, so that Sandbox cannot know it already.
UUID normal = UUID.Random(), specular = UUID.Random();
bool Known(OSD answer) => ((answer as OSDArray)?.FirstOrDefault() as OSDMap)?["Material"] is OSDMap what
    && what["NormMap"].AsUUID() == normal && what["SpecMap"].AsUUID() == specular
    && what["NormRepeatX"].AsInteger() == 20000 && what["SpecExp"].AsInteger() == 51;
var a = await Login(args[1], "Welcome");
var b = await Login(args[2], "Welcome");
var built = await Appears(a, () => a.Objects.AddPrim(a.Network.CurrentSim, ObjectManager.BuildBasicShape(PrimType.Box), UUID.Zero,
    a.Self.SimPosition + new Vector3(3, 0, 1), new Vector3(1, 1, 1), Quaternion.Identity));
var given = await Materials(a, HttpMethod.Put, new OSDMap { ["FullMaterialsPerFace"] = new OSDArray { new OSDMap {
    ["ID"] = (int)built.LocalID, ["Face"] = 2, ["Material"] = new OSDMap {
        ["NormMap"] = normal, ["NormRepeatX"] = 20000, ["NormRepeatY"] = 10000,
        ["SpecMap"] = specular, ["SpecRepeatX"] = 10000, ["SpecRepeatY"] = 10000,
        ["SpecColor"] = new OSDArray { 255, 200, 100, 255 }, ["SpecExp"] = 51, ["EnvIntensity"] = 7,
        ["AlphaMaskCutoff"] = 0, ["DiffuseAlphaMode"] = 1 } } } });
Primitive Seen(GridClient who, uint id) => who.Network.CurrentSim.ObjectsPrimitives.GetValueOrDefault(id);
var material = new UUID(((given as OSDArray)?.FirstOrDefault() as OSDMap)?["ID"].AsBinary() ?? new byte[16], 0);
Check("the region gives the material an id", material != UUID.Zero, given);
Primitive ToB() => b.Network.CurrentSim.ObjectsPrimitives.GetValueOrDefault(built.LocalID);
Check("the other bot sees it on the face", await Until(() => ToB() is { } box && On(box, 2) == material && On(box, 1) == UUID.Zero));
Check("and can ask what it is", Known(await Materials(b, HttpMethod.Post, new OSDArray { OSD.FromBinary(material.GetBytes()) })));

InventoryItem taken = null;
a.Inventory.ItemReceived += (_, e) => { if (e.Item is InventoryObject) taken = e.Item; };
var folder = a.Inventory.FindFolderForType(AssetType.Object);
a.Inventory.RequestDeRezToInventory(built.LocalID, DeRezDestination.AgentInventoryTake, folder, UUID.Random());
Check("the box is taken", await Until(() => Seen(a, built.LocalID) == null));
await Task.Delay(2000);
var held = (await a.Inventory.FolderContentsAsync(folder, a.Self.AgentID, false, true, InventorySortOrder.ByName, CancellationToken.None))
    ?.OfType<InventoryObject>().FirstOrDefault();
Check("and is in the inventory", held != null || taken != null);
held ??= taken as InventoryObject;
await a.Network.LogoutAsync();
await b.Network.LogoutAsync();
await Task.Delay(2000);

var again = await Login(args[1], "Sandbox");
var put = await Appears(again, () => again.Inventory.RequestRezFromInventory(again.Network.CurrentSim, Quaternion.Identity,
    again.Self.SimPosition + new Vector3(3, 0, 1), held));
Check("in the other region the face still names it", await Until(() => On(Seen(again, put.LocalID), 2) == material),
      Seen(again, put.LocalID)?.Textures?.GetBytes() is { } sent ? Convert.ToHexString(sent) : "no textures");
var answer = await Materials(again, HttpMethod.Post, new OSDArray { OSD.FromBinary(material.GetBytes()) });
Check("and that region knows what it is", Known(answer), answer);
again.Inventory.RequestDeRezToInventory(put.LocalID, DeRezDestination.AgentInventoryTake, folder, UUID.Random());
await Task.Delay(1000);
await again.Network.LogoutAsync();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;
