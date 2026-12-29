// Two bots, A and B, neither of which makes its own appearance. The region
// bakes what they wear on a thread of its own, so it must go on answering while
// it does, and both must end up dressed.
//
// outfit <login uri> <first.last of A> <first.last of B>
// HOMEWORLDZ_BOT_PASSWORD holds the password of both. The grid needs a region
// named Welcome.
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Text;
using LibreMetaverse;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length != 3 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: outfit <login uri> <first.last> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
    return 2;
}
int bad = 0;
void Check(string what, bool ok, object saw = null) {
    Console.WriteLine(ok ? $"PASS {what}" : $"FAIL {what}  saw: {saw}");
    if (!ok) bad++;
}
async Task<bool> Until(Func<bool> done, double seconds = 15) {
    for (int i = 0; i < seconds * 20 && !done(); i++) await Task.Delay(50);
    return done();
}
async Task<(GridClient, ConcurrentQueue<AvatarAppearanceEventArgs>)> Login(string account) {
    var made = new GridClient();
    made.Settings.Agent.SendAppearance = false;
    var seen = new ConcurrentQueue<AvatarAppearanceEventArgs>();
    made.Avatars.AvatarAppearance += (_, e) => seen.Enqueue(e);
    var name = account.Split('.', 2);
    if (!await made.Network.LoginAsync(new LoginParams(made, name[0], name[1], pass, "outfit-test", "1.0", args[0]) {
            Start = NetworkManager.StartLocation("Welcome", 60, 148, 30)
        })) throw new Exception("login: " + made.Network.LoginMessage);
    if (!await Until(() => made.Network.CurrentSim?.Caps?.CapabilityURI("EventQueueGet") != null))
        throw new Exception("no capabilities for " + account);
    return (made, seen);
}
// Head, upper body, lower body, eyes and hair; the rest are for things not worn.
bool Dressed(AvatarAppearanceEventArgs look) =>
    new[] { 8, 9, 10, 11, 20 }.All(face => look.FaceTextures[face] is { } worn && worn.TextureID != look.DefaultTexture.TextureID)
    && look.VisualParams.Count > 200;

var (a, seenByA) = await Login(args[1]);
var region = new Uri(a.Network.CurrentSim.Caps.CapabilityURI("EventQueueGet").GetLeftPart(UriPartial.Authority));

// Asks the region something trivial over and over: how long its loop was ever busy.
using var web = new HttpClient { Timeout = TimeSpan.FromSeconds(30) };
var stop = new CancellationTokenSource();
long slowest = 0;
int asked = 0;
var asking = Task.Run(async () => {
    while (!stop.IsCancellationRequested) {
        var clock = Stopwatch.StartNew();
        await web.GetAsync(new Uri(region, "/ready"));
        slowest = Math.Max(slowest, clock.ElapsedMilliseconds);
        asked++;
        await Task.Delay(10);
    }
});

var (b, seenByB) = await Login(args[2]);
UUID A = a.Self.AgentID, B = b.Self.AgentID;
Check("A sees B dressed", await Until(() => seenByA.Any(look => look.AvatarID == B && Dressed(look))), seenByA.Count);
Check("B sees A dressed", await Until(() => seenByB.Any(look => look.AvatarID == A && Dressed(look))), seenByB.Count);

// B asks for its own, as a viewer that no longer bakes does. All at once, so
// that they wait together, and each is answered.
seenByA.Clear();
seenByB.Clear();
var bake = b.Network.CurrentSim.Caps.CapabilityURI("UpdateAvatarAppearance");
Check("B is offered the bake", bake != null);
if (bake != null) {
    var answers = await Task.WhenAll(Enumerable.Range(501, 4).Select(async version => {
        var reply = await web.PostAsync(bake, new StringContent(
            $"<?xml version=\"1.0\"?><llsd><map><key>cof_version</key><integer>{version}</integer></map></llsd>",
            Encoding.UTF8, "application/llsd+xml"));
        return await reply.Content.ReadAsStringAsync();
    }));
    Check("each request is answered with success", answers.All(answer => answer.Contains("<boolean>1</boolean>")), string.Join(" ", answers));
    bool All(ConcurrentQueue<AvatarAppearanceEventArgs> seen) => Enumerable.Range(501, 4).All(version =>
        seen.Any(look => look.AvatarID == B && look.COFVersion == version && Dressed(look)));
    Check("A hears of each at the version asked for", await Until(() => All(seenByA)), string.Join(" ", seenByA.Select(look => look.COFVersion)));
    // Sent at once, they can arrive in any order, and a viewer drops a look of its
    // own that is older than the one it has.
    Check("B ends with the newest it asked for", await Until(() => seenByB.LastOrDefault(look => look.AvatarID == B) is { COFVersion: 504 } last && Dressed(last)), string.Join(" ", seenByB.Select(look => look.COFVersion)));
}

// One that leaves before it is dressed must cost the region nothing.
b.Network.Logout();
var (c, _) = await Login(args[2]);
c.Network.Logout();
await Task.Delay(2000);
stop.Cancel();
await asking;
Console.WriteLine($"asked {asked} times, slowest answer {slowest} ms");
Check("the region never stopped answering", asked > 50 && slowest < 400, slowest);
a.Network.Logout();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;
