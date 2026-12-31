// Drives a scripted car: A builds it in Welcome, sits, and steers it by the
// controls its script takes, across the border into Sandbox. Then the other
// functions that move things, and pushing B.
//
// vehicles <login uri> <first.last of A> <first.last of B>
// HOMEWORLDZ_BOT_PASSWORD holds the password of both. For a local grid
// (run-local.sh vehicles). It takes about a minute.
using System.Collections.Concurrent;
using System.Text;
using LibreMetaverse;
using LibreMetaverse.Packets;

string pass = Environment.GetEnvironmentVariable("HOMEWORLDZ_BOT_PASSWORD");
if (args.Length != 3 || string.IsNullOrEmpty(pass)) {
    Console.WriteLine("usage: vehicles <login uri> <first.last> <first.last>, with HOMEWORLDZ_BOT_PASSWORD set");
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
async Task<GridClient> Login(string account, int x) {
    var made = new GridClient();
    made.Settings.Agent.SendAppearance = false;
    var name = account.Split('.', 2);
    if (!await made.Network.LoginAsync(new LoginParams(made, name[0], name[1], pass, "vehicle-test", "1.0", args[0]) {
            Start = NetworkManager.StartLocation("Welcome", x, 148, 30)   // clear of the live Welcome's hill
        })) throw new Exception("login: " + made.Network.LoginMessage);
    return made;
}

var a = await Login(args[1], 200);
var b = await Login(args[2], 60);
var said = new ConcurrentQueue<string>();
a.Self.ChatFromSimulator += (_, e) => { if (e.Type == ChatType.OwnerSay) { said.Enqueue(e.Message); Console.WriteLine("  script: " + e.Message); } };
var taken = new ConcurrentQueue<ScriptControlChangePacket.DataBlock>();
a.Network.RegisterCallback(PacketType.ScriptControlChange, (_, e) => {
    foreach (var block in ((ScriptControlChangePacket)e.Packet).Data) taken.Enqueue(block);
});
int cameras = 0;
a.Network.RegisterCallback(PacketType.SetFollowCamProperties, (_, _) => cameras++);
await Task.Delay(4000);
bool Said(string what) => said.Any(line => line.StartsWith(what));

async Task<Primitive> Rez(GridClient who, Vector3 at, Vector3 size, string script) {
    var sim = who.Network.CurrentSim;
    var before = sim.ObjectsPrimitives.Keys.ToHashSet();
    who.Objects.AddPrim(sim, ObjectManager.BuildBasicShape(PrimType.Box), UUID.Zero, at, size, Quaternion.Identity);
    Primitive box = null;
    await Until(() => (box = sim.ObjectsPrimitives.Values.FirstOrDefault(p => !before.Contains(p.LocalID) && Math.Abs(p.Position.X - at.X) + Math.Abs(p.Position.Y - at.Y) < 2)) != null);
    if (box == null) throw new Exception($"the box did not appear at {at} in {sim.Name}; new: " + string.Join(" ", sim.ObjectsPrimitives.Values.Where(p => !before.Contains(p.LocalID)).Select(p => p.Position)));
    who.Objects.DeselectObject(sim, box.LocalID);
    var item = await who.Inventory.CreateItemAsync(who.Inventory.FindFolderForType(AssetType.LSLText), "Script", "",
        AssetType.LSLText, UUID.Zero, InventoryType.LSL, PermissionMask.All);
    var made = await who.Inventory.RequestUpdateScriptAgentInventoryAsync(Encoding.UTF8.GetBytes(script), item.UUID, true);
    if (!made.uploadSuccess)
        throw new Exception("script: " + made.uploadStatus);
    item.AssetUUID = made.assetID;
    who.Inventory.CopyScriptToTask(box.LocalID, item, true);
    return box;
}
Primitive Seen(UUID id) => a.Network.CurrentSim.ObjectsPrimitives.Values.FirstOrDefault(p => p.ID == id);
void Hold(AgentManager.ControlFlags keys) {
    a.Self.Movement.AtPos = keys.HasFlag(AgentManager.ControlFlags.AGENT_CONTROL_AT_POS);
    a.Self.Movement.YawPos = keys.HasFlag(AgentManager.ControlFlags.AGENT_CONTROL_YAW_POS);
    a.Self.Movement.SendUpdate(true);
}

// A car, as scripts for one go: the seat gives the script the controls, and
// the keys set the motors.
const string car = """
    vector start;
    default {
        state_entry() {
            llSitTarget(<0.0, 0.0, 0.6>, ZERO_ROTATION);
            llSetVehicleType(VEHICLE_TYPE_CAR);
            llSetVehicleFloatParam(VEHICLE_LINEAR_MOTOR_DECAY_TIMESCALE, 0.5);
            llSetVehicleFloatParam(VEHICLE_ANGULAR_MOTOR_DECAY_TIMESCALE, 0.5);
            llSetVehicleVectorParam(VEHICLE_ANGULAR_FRICTION_TIMESCALE, <0.5, 0.5, 0.5>);
            llSetVehicleVectorParam(VEHICLE_LINEAR_FRICTION_TIMESCALE, <1.5, 0.3, 1000.0>);
            llSetVehicleFloatParam(VEHICLE_VERTICAL_ATTRACTION_TIMESCALE, 1.0);
            // At one height everywhere, clear of the banks at a region's edge.
            llRemoveVehicleFlags(VEHICLE_FLAG_HOVER_UP_ONLY | VEHICLE_FLAG_HOVER_TERRAIN_ONLY);
            llSetVehicleFlags(VEHICLE_FLAG_HOVER_GLOBAL_HEIGHT);
            llSetVehicleFloatParam(VEHICLE_HOVER_HEIGHT, 26.0);
            llSetVehicleFloatParam(VEHICLE_HOVER_EFFICIENCY, 1.0);
            llSetVehicleFloatParam(VEHICLE_HOVER_TIMESCALE, 0.3);
            llSetTimerEvent(120.0);
            llOwnerSay("ready");
        }
        timer() { llDie(); }
        changed(integer what) {
            if (what & CHANGED_LINK) {
                key driver = llAvatarOnSitTarget();
                if (driver) llRequestPermissions(driver, PERMISSION_TAKE_CONTROLS | PERMISSION_CONTROL_CAMERA);
                else { llSetStatus(STATUS_PHYSICS, FALSE); llOwnerSay("empty " + (string)llGetPermissions()); }
            }
        }
        run_time_permissions(integer given) {
            llOwnerSay("given " + (string)given);
            llTakeControls(CONTROL_FWD | CONTROL_BACK | CONTROL_ROT_LEFT | CONTROL_ROT_RIGHT, TRUE, FALSE);
            llSetCameraParams([CAMERA_ACTIVE, 1, CAMERA_DISTANCE, 8.0, CAMERA_FOCUS_OFFSET, <2.0, 0.0, 1.0>]);
            llSetStatus(STATUS_PHYSICS, TRUE);
        }
        control(key who, integer level, integer edge) {
            if (level & edge) llOwnerSay("down " + (string)(level & edge) + " in " + llGetRegionName());
            if (~level & edge) llOwnerSay("up " + (string)(~level & edge));
            if (level & CONTROL_FWD) llSetVehicleVectorParam(VEHICLE_LINEAR_MOTOR_DIRECTION, <12.0, 0.0, 0.0>);
            if (level & CONTROL_ROT_LEFT) llSetVehicleVectorParam(VEHICLE_ANGULAR_MOTOR_DIRECTION, <0.0, 0.0, 1.5>);
        }
    }
    """;
var at = a.Self.SimPosition;
var built = await Rez(a, at + new Vector3(3, 0, 1), new Vector3(3, 1.5f, 0.5f), car);
Check("the car's script starts", await Until(() => Said("ready")), string.Join("|", said));
a.Self.RequestSit(built.ID, Vector3.Zero);
a.Self.Sit();
Check("its seat gives it the controls and camera", await Until(() => Said("given 2052")), string.Join("|", said));
Check("and the viewer is told which are taken",
      await Until(() => taken.Any(t => t.TakeControls && t.Controls == 0x303 && !t.PassToAgent)));
Check("and how its camera follows", await Until(() => cameras > 0));
await Task.Delay(1500);

var from = Seen(built.ID).Position;
Hold(AgentManager.ControlFlags.AGENT_CONTROL_AT_POS);
Check("the script hears the key", await Until(() => Said("down 1 ")), string.Join("|", said));
await Task.Delay(1500);
var now = Seen(built.ID);
Check("the car drives forward", now.Position.X - from.X > 5 && Math.Abs(now.Position.Y - from.Y) < 1, now.Position - from);
Check("level, at the height it was set to", Math.Abs(now.Position.Z - 26) < 0.3, now.Position.Z);

// Straight on, over the border at x 256.
Check("over the border with its driver", await Until(() => a.Network.CurrentSim.Name == "Sandbox", 20), a.Network.CurrentSim.Name);
Check("and it is there to see", await Until(() => Seen(built.ID) != null, 10));
await Task.Delay(1500);
Check("holding one key was one press", said.Count(line => line.StartsWith("down 1 ")) == 1, string.Join("|", said));
Check("and its driver was asked for the controls once", said.Count(line => line.StartsWith("given ")) == 1);
Hold(0);
Check("the script goes on hearing the keys", await Until(() => Said("up 1")), string.Join("|", said));
var arrived = Seen(built.ID)?.Position ?? Vector3.Zero;
Hold(AgentManager.ControlFlags.AGENT_CONTROL_AT_POS);
Check("in the region it has come to", await Until(() => Said("down 1 in Sandbox")), string.Join("|", said));
Hold(AgentManager.ControlFlags.AGENT_CONTROL_AT_POS | AgentManager.ControlFlags.AGENT_CONTROL_YAW_POS);
await Task.Delay(2000);
Hold(0);
now = Seen(built.ID);
Check("it still drives, and turns left", now != null && now.Position.X > arrived.X + 3 && now.Position.Y > arrived.Y + 1,
      $"{arrived} to {now?.Position}");
await Task.Delay(6000);
var before = Seen(built.ID).Position;
await Task.Delay(1000);
Check("with no key held it rolls to a stop", Vector3.Distance(before, Seen(built.ID).Position) < 0.5,
      Vector3.Distance(before, Seen(built.ID).Position));
Check("its driver is still seated", a.Self.SittingOn != 0, a.Self.SittingOn);
a.Self.Stand();
Check("standing up takes the controls back", await Until(() => Said("empty 0") && taken.Any(t => !t.TakeControls)),
      string.Join("|", said));

// What else moves things, and says when it is there.
const string mover = """
    integer goal;
    default {
        state_entry() {
            llSetStatus(STATUS_PHYSICS, TRUE);
            goal = llTarget(llGetPos() + <4.0, 0.0, 3.0>, 0.3);
            llMoveToTarget(llGetPos() + <4.0, 0.0, 3.0>, 0.5);
        }
        at_target(integer which, vector place, vector here) {
            llTargetRemove(goal);
            llOwnerSay("arrived " + (string)(which == goal && llVecDist(place, here) <= 0.3));
            llStopMoveToTarget();
            llSetForce(<0.0, 0.0, 9.81> * llGetMass(), FALSE);
            llSetTimerEvent(3.0);
        }
        timer() {
            llSetTimerEvent(0.0);
            // It drifts on at up to 0.6 m/s from its arrival; falling, it would be at 29.
            llOwnerSay("fell " + (string)(llFabs(llGetVel() * <0.0, 0.0, 1.0>) > 2.0) + " mass " + (string)llGetMass());
            llDie();
        }
    }
    """;
await Rez(a, a.Self.SimPosition + new Vector3(0, 4, 1), new Vector3(1, 1, 1), mover);
Check("a thing goes to its target and says so", await Until(() => Said("arrived 1"), 15), string.Join("|", said));
Check("and a force as great as its weight holds it up", await Until(() => Said("fell 0"), 8), string.Join("|", said));

const string pusher = "default { state_entry() { llOwnerSay(\"pushing\"); llPushObject(\"@\", <0.0, 0.0, 20.0>, ZERO_VECTOR, FALSE); llSetTimerEvent(5.0); } timer() { llDie(); } }";
b.Self.Fly(false);
await Task.Delay(1000);
float stood = b.Self.SimPosition.Z, rose = 0;
string bothFor = pusher.Replace("@", b.Self.AgentID.ToString());
_ = Rez(b, b.Self.SimPosition + new Vector3(2, 0, 1), new Vector3(0.5f, 0.5f, 0.5f), bothFor);
await Until(() => { rose = Math.Max(rose, b.Self.SimPosition.Z - stood); return rose > 2; }, 12);
Check("a push lifts someone off the ground", rose > 2, rose);

Console.WriteLine(bad == 0 ? "ALL PASS" : $"{bad} FAILED");
await a.Network.LogoutAsync();
await b.Network.LogoutAsync();
return bad == 0 ? 0 : 1;
