// Two bots, A and B, go through friendship as two viewers would: offers, the
// online and map rights, a friend who hides, and messages between them.
//
// friends <login uri> <first.last of A> <first.last of B>
// HOMEWORLDZ_BOT_PASSWORD holds the password of both. The grid needs regions
// named Welcome and Sandbox. The bots must not be friends beforehand, and are
// not friends afterwards.
using System.Collections.Concurrent;
using LibreMetaverse;
using LibreMetaverse.Packets;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length != 3 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: friends <login uri> <first.last> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
    return 2;
}
string uri = args[0];
int bad = 0;
void Check(string what, bool ok, string saw = "") {
    Console.WriteLine(ok ? $"PASS {what}" : $"FAIL {what}  saw: {saw}");
    if (!ok) bad++;
}

var a = new Bot();
var b = new Bot();
if (!a.Login(uri, args[1], pass, "Welcome") || !b.Login(uri, args[2], pass, "Sandbox")) { Console.WriteLine("FAIL login"); return 2; }
await Task.Delay(4000);
Console.WriteLine($"A in {a.C.Network.CurrentSim.Name}, B in {b.C.Network.CurrentSim.Name}");
UUID A = a.C.Self.AgentID, B = b.C.Self.AgentID;

// Waits for something expected, for up to 8 s, then a little longer for
// anything that should not have come.
async Task Until(Func<bool> done) {
    for (int i = 0; i < 80 && !done(); i++) await Task.Delay(100);
    await Task.Delay(700);
}

// Does something, then compares everything each bot heard. Null skips a bot.
async Task Step(string what, Action act, string[] wantA, string[] wantB) {
    a.Heard.Clear();
    b.Heard.Clear();
    act();
    if (wantA?.Length > 0 || wantB?.Length > 0)
        await Until(() => a.Heard.Count >= (wantA?.Length ?? 0) && b.Heard.Count >= (wantB?.Length ?? 0));
    else
        await Task.Delay(2500);
    foreach (var (n, bot, want) in new[] { ("A", a, wantA), ("B", b, wantB) }) {
        if (want == null) continue;
        var got = bot.Heard.ToArray();
        Check($"{what} [{n}]", got.OrderBy(x => x).SequenceEqual(want.OrderBy(x => x), StringComparer.OrdinalIgnoreCase), string.Join(" | ", got));
    }
}

// A asks where B is, as opening the map on a friend does.
async Task Find(string what, bool found) {
    a.Place = null;
    a.C.Friends.MapFriend(B);
    if (found) await Until(() => a.Place != null); else await Task.Delay(2500);
    var at = b.C.Self.GlobalPosition;
    Check(what, found ? a.Place is { } p && Math.Abs(p.X - at.X) < 3 && Math.Abs(p.Y - at.Y) < 3 : a.Place == null, $"place {a.Place} B at {at}");
}

const string away = "im System: User not online - message will be stored and delivered later.";
UUID offer = UUID.Zero;
await Step("offer", () => a.C.Friends.OfferFriendship(B, "hello"), null, null);
Check("offer arrives across regions", b.Offers.TryDequeue(out offer), string.Join(" | ", b.Heard));
await Step("decline", () => b.C.Friends.DeclineFriendship(A, offer), null, null);
Check("declined: neither sees the other online", !a.Heard.Concat(b.Heard).Any(x => x.StartsWith("online")), string.Join(" | ", a.Heard.Concat(b.Heard)));
await Step("offer again", () => a.C.Friends.OfferFriendship(B, "hello"), null, null);
Check("second offer arrives", b.Offers.TryDequeue(out offer), string.Join(" | ", b.Heard));
await Step("accept", () => b.C.Friends.AcceptFriendship(A, offer), null, null);
Check("accepted: both see online", a.Heard.Contains("online") && b.Heard.Contains("online"), $"A {string.Join(" | ", a.Heard)} / B {string.Join(" | ", b.Heard)}");
await Find("not on the map before it is allowed", false);
await Step("map on alone", () => b.Grant(A, 2), new[] { "rights 3" }, new[] { "rights 3" });
await Find("found on the map in another region", true);
await Step("map off, online kept", () => b.Grant(A, 1), new[] { "rights 1" }, new[] { "rights 1" });
await Find("not found with the map off", false);
await Step("map on with online", () => b.Grant(A, 3), new[] { "rights 3" }, new[] { "rights 3" });
await Step("online off takes the map", () => b.Grant(A, 2), new[] { "rights 0", "offline" }, new[] { "rights 0" });
await Find("not found while hiding", false);
await Step("edit objects alone shows nobody", () => b.Grant(A, 4), Array.Empty<string>(), new[] { "rights 0" });
await Step("IM to a hidden friend, other region", () => a.C.Self.InstantMessage(B, "one"), new[] { away }, new[] { $"im {a.Name}: one" });
await Step("IM from the hidden friend", () => b.C.Self.InstantMessage(A, "two"), new[] { $"im {b.Name}: two" }, Array.Empty<string>());
a.Heard.Clear();
b.Logout();
await Task.Delay(3000);
Check("hidden friend logs out: A hears nothing", a.Heard.IsEmpty, string.Join(" | ", a.Heard));
await Step("IM to a hidden friend who is away", () => a.C.Self.InstantMessage(B, "three"), new[] { away }, null);
a.Heard.Clear();
b = new Bot();
if (!b.Login(uri, args[2], pass, "Welcome")) { Console.WriteLine("FAIL relogin"); return 2; }
await Task.Delay(1500);
b.Ask();
await Until(() => !b.Heard.IsEmpty);
await Task.Delay(2500);
Check("hidden friend logs in, same region: A hears nothing", a.Heard.IsEmpty, string.Join(" | ", a.Heard));
Check("the stored message is delivered", b.Heard.Any(x => x.EndsWith(": three")), string.Join(" | ", b.Heard));
Check("both in Welcome", b.C.Network.CurrentSim.Name == a.C.Network.CurrentSim.Name, b.C.Network.CurrentSim.Name);
await Step("IM to a hidden friend, same region", () => a.C.Self.InstantMessage(B, "four"), new[] { away }, new[] { $"im {a.Name}: four" });
await Step("online on again", () => b.Grant(A, 1), new[] { "rights 1", "online" }, new[] { "rights 1" });
await Step("IM to a visible friend, same region", () => a.C.Self.InstantMessage(B, "five"), Array.Empty<string>(), new[] { $"im {a.Name}: five" });
await Step("map on in the same region", () => b.Grant(A, 3), new[] { "rights 3" }, new[] { "rights 3" });
await Find("found on the map in the same region", true);
await Step("remove", () => a.C.Friends.TerminateFriendship(B), null, null);
Check("the removed friend is told", b.Heard.Contains("removed"), string.Join(" | ", b.Heard));
await Find("not found once removed", false);
b.Logout();
await Task.Delay(2000);
a.C.Friends.OfferFriendship(B, "later");
await Task.Delay(3000);
b = new Bot();
if (!b.Login(uri, args[2], pass, "Sandbox")) { Console.WriteLine("FAIL relogin"); return 2; }
await Task.Delay(1500);
b.Ask();
await Until(() => !b.Offers.IsEmpty);
Check("an offer waits for a login", b.Offers.TryDequeue(out offer), string.Join(" | ", b.Heard));
b.C.Friends.DeclineFriendship(A, offer);
await Task.Delay(1500);
a.Logout();
b.Logout();
Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
return bad == 0 ? 0 : 1;

class Bot {
    public readonly GridClient C = new();
    public readonly ConcurrentQueue<string> Heard = new();
    public readonly ConcurrentQueue<UUID> Offers = new();
    public (double X, double Y)? Place;
    public string Name = "";

    public Bot() {
        C.Settings.Agent.MultipleSims = false;
        void On(PacketType type, Action<Packet> handle) => C.Network.RegisterCallback(type, (_, e) => handle(e.Packet));
        On(PacketType.OnlineNotification, _ => Heard.Enqueue("online"));
        On(PacketType.OfflineNotification, _ => Heard.Enqueue("offline"));
        On(PacketType.ChangeUserRights, p => Heard.Enqueue("rights " + ((ChangeUserRightsPacket)p).Rights[0].RelatedRights));
        On(PacketType.TerminateFriendship, _ => Heard.Enqueue("removed"));
        On(PacketType.FindAgent, p => {
            var at = ((FindAgentPacket)p).LocationBlock[0];
            Place = (at.GlobalX, at.GlobalY);
        });
        On(PacketType.ImprovedInstantMessage, p => {
            var m = ((ImprovedInstantMessagePacket)p).MessageBlock;
            if (m.Dialog == 38) { Offers.Enqueue(m.ID); return; } // a friendship offer
            Heard.Enqueue((m.Dialog == 0 ? "im " : $"im({m.Dialog}) ") + Utils.BytesToString(m.FromAgentName) + ": " + Utils.BytesToString(m.Message));
        });
    }

    public bool Login(string uri, string user, string pass, string region) {
        var name = user.Split('.', 2);
        var login = new LoginParams(C, name[0], name[1], pass, "friends-test", "1.0", uri) {
            Start = NetworkManager.StartLocation(region, 128, 128, 30)
        };
        bool ok = C.Network.LoginAsync(login).GetAwaiter().GetResult();
        Name = C.Self.Name;
        if (!ok) Console.WriteLine("login: " + C.Network.LoginMessage);
        return ok;
    }

    // 1 see online, 2 see on the map, 4 edit objects.
    public void Grant(UUID friend, int rights) => C.Friends.GrantRights(friend, (FriendRights)rights);

    // Asks for stored messages, as Firestorm does on login.
    public void Ask() => C.Network.SendPacket(new RetrieveInstantMessagesPacket {
        AgentData = { AgentID = C.Self.AgentID, SessionID = C.Self.SessionID }
    });

    public void Logout() => C.Network.Logout();
}
