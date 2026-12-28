# Scripting decisions awaiting review

Choices made while building Falcon and its region functions without the operator present. Each stands until reviewed; strike an entry once it is confirmed or changed.

1. A state may share its name with a global or function (Halcyon's rule). Tailslide's scope1.lsl expects a refusal; Falcon compiles it.
2. Integer literals follow Second Life: decimal up to 4294967295 wraps to 32 bits, anything larger (decimal or hex) is -1. Was a compile error.
3. (Superseded by 13.)
4. Bytecode ABI 9 / snapshot v7: script state saved by older builds (inventory items, region.db) is not restored; those scripts start fresh once.
5. `state x;` inside state_exit just ends state_exit (the change under way continues).
6. A timer keeps running across a state change (as SL); only its queued event is dropped.
7. (Superseded by 11.)
8. The compiler accepts every function and event in the index. A function nothing answers yet returns its type's empty value; the owner is told once per script ("llSetText is not available on this grid yet; the script goes on without it."). Was: compile error.
9. Non-constant global initializers run once before state_entry (InWorldz rule); SL refuses them.
10. Local variables are block-scoped (inner block may redeclare a name).
11. A label name may be reused in different blocks; a jump goes to the innermost enclosing one.
12. Assignment inside a larger expression: `a + b = c` is `a + (b = c)` (LSL's own grammar).
13. Vector literal: first two components are full expressions; from the third on, comparisons/shifts need brackets.
14. llList2Vector/llList2Rot convert a string element (InWorldz); SL returns zero.
15. llComputeHash/llHMAC with an unknown algorithm return "" rather than a script error.
16. llEscapeURL escapes everything but letters and digits (SL rule).
17. A handler may declare `string` where the event passes a key (InWorldz).
18. One stray `)` before the `;` of an assignment statement is ignored (Halcyon).
19. A function missing a return on some path is still a compile error (SL/Tailslide E10019), although tailslide's retval.lsl corpus script expects otherwise.
20. Script memory limit: 128 KiB of variables per script (Falcon's own count: 16 bytes per value/list element + string bytes). SL gives Mono 64 KiB; 128 keeps a full script under the 256 KiB state cap. Past it: "Stack-Heap Collision".
21. Any runtime error stops the script (already so) and now tells the owner: "Script run-time error: Math Error (line 12). The script has stopped."
22. iwMatchString regex uses ECMAScript syntax (std::regex), not .NET's; an invalid pattern matches nothing. iwMatchList's unsupported modes return 0 instead of a script error.
23. iwParseString2List, llSignRSA/llVerifyRSA are not implemented yet (compile; return empty).
24. Script chat: llWhisper 10 m, llSay 20 m, llShout 100 m, llRegionSay region-wide (never channel 0), llRegionSayTo one avatar or object. Text over 1023 bytes is cut (was dropped).
25. Avatars' chat on any channel reaches listening scripts (was channel 0 only, viewers only). A prim never hears itself; one listen event per script per message. Max 65 listens. Listens end on state change/reset and travel in carried state (runtime state version 2).
26. Worn objects speak, hear and report llGetPos from the wearer's position (no attachment-point offset).
27. llSetObjectName/Desc change the name in memory at once; it is persisted with the next scene save, not immediately.
28. llDetectedTouchFace/UV/ST/Pos return SL's "not known" values; llDetectedGroup 0. llGetEnergy 1.0.
29. llGetInventoryKey gives the asset id only for full-perm items (SL rule).
30. llSetText: saved with the 30 s scene save, not immediately; text over 254 bytes is cut on the wire. Session (Homeworldz client) path does not carry hover text yet.
31. llDialog/llTextBox: over-long message (511) or labels (24) are cut, >12 buttons dropped, empty list gives "OK" (SL raises a script error instead). The reply is heard within 20 m of the asking object. Viewer path only; the Homeworldz client has no dialog yet.
32. Avatar queries (llGetAgentSize, llGetDisplayName, llGetUsername, llName2Key, llKey2Name) know only avatars in this region; display name = the avatar's name, username = lowercased with a dot.
33. llGetAgentList answers the whole region for the parcel scopes too. llGetObjectDetails answers OBJECT_UNKNOWN_DETAIL (-1) for details the region does not keep (script counts, costs, mass, group...).
34. llList2ListSlice counts strides from `start`. llXorBase64Strings = the Correct version. llGetStartParameter always 0 (no llRezObject yet); llMinEventDelay/llScriptProfiler are no-ops.
35. Notecards: read synchronously on the region thread (cached by asset, 64 entries); a line over 1023 bytes is cut; a trailing newline does not make an extra line; embedded items are not special-cased; a missing notecard returns NULL_KEY and raises no event.
36. iwParseString2List is Falcon's own reading of the options (keepnulls, trimstrings, maxsplits, capitalize, autocast); a leading delimiter adds no empty piece unless keepnulls is set, where Halcyon always added one.
37. llSetMemoryLimit may lower a script's limit, never raise it past 128 KiB; the lowered limit is not kept across a region restart. llGetSPMaxMemory answers what is used now.
38. No function forces a script to sleep (Second Life delays llSetPos 0.2 s, llInstantMessage 2 s and so on).
39. The ground functions measure the terrain a metre either side of the point. llWind is still air, llCloud clear sky.
40. Sun and moon follow the region's or estate's sun hour (6 = rising in the east, 12 = overhead); the day is four hours long and does not advance by itself.
41. llGetRegionFPS answers 45 and llGetRegionTimeDilation 1.0, neither measured.
42. llGetParcelDetails answers name, description, owner, group, area, id, see-avatars (always 1), landing point, look-at, routing and flags; prim counts are left out.
43. llGetAnimation is worked out from how the avatar is moving (Standing, Walking, Running, Flying, Hovering, Jumping, Falling Down, Sitting, Sitting on Ground); no turning, crouching or landing states.
44. llRequestAgentData: online means in this region; a name comes from the grid for anyone; born is never answered; rating is zeroes and pay info 0. llRequestUserKey knows only avatars in this region.
45. llGetMass is each prim's box volume times its density over 100 (a metre cube weighs 10); an avatar weighs 1.9. Bounding boxes treat every prim as its box.
46. llSameGroup is always 0 (the region keeps no groups).
47. llSetScriptState, llResetOtherScript and llRemoveInventory of a script take effect when the tick's scripts have run, not mid-event.
48. Script-driven movement (llSetPos, llSetRot, llSetScale, llSetPrimitiveParams and kin) is kept by the 30 s scene save, not at once, and has no distance limit: llSetPos is not capped at 10 m and behaves as llSetRegionPos. A root is kept inside the region (a script cannot push its object over a border).
49. A physical object is not moved or turned by llSetPos/llSetRot (the call is ignored).
50. llSetRot and PRIM_ROTATION on a child prim reproduce Second Life's old fault (the root's rotation is applied to the value), since scripts are written around it; llSetLocalRot and PRIM_ROT_LOCAL are exact.
51. llSetPrimitiveParams understands material, physics, phantom, temp-on-rez, position, size, rotation, type, texture, colour, bump/shiny, fullbright, texgen, glow, text, name, description, local position/rotation, physics shape type, slice, click action, sit target and link target. Flexible, light, omega, specular, normal, alpha mode, projector, reflection probe and the sit flags are read past without effect; any other rule ends the list. A sculpt PRIM_TYPE is read and not applied.
52. A mesh prim reports 8 faces (the region does not read the count from the mesh asset).
53. Changing a prim from a script does not raise the changed event (CHANGED_COLOR, CHANGED_SCALE and so on).
54. llDie removes the object at the end of the tick, the way a temporary object expires; anyone seated is stood up first; a worn object ignores it.
55. llSetStatus honours STATUS_PHYSICS and STATUS_PHANTOM only.
56. llGetTexture answers the name of a texture in the prim's contents, and the key otherwise whatever its permissions.
57. llTargetOmega spins the prim in the viewer only (each viewer turns it for itself), for physical objects too; a gain of zero stops it, any other gain is the same spin. PRIM_OMEGA is the same setting. The spin is saved with the prim.
58. llParticleSystem is saved with the prim and survives a restart, a take and a crossing. A malformed rule list, or an unknown rule, turns the particles off rather than raising a script error.
59. A looping sound (llLoopSound and kin) belongs to the prim and is saved with it; its reach defaults to 20 m. Sounds played once are sent to every viewer in the region with no distance cut-off, and llTriggerSoundLimited ignores its box.
60. llSetSoundQueueing does nothing: each sound starts at once.
61. Spin, particles and sounds reach viewers only; the Homeworldz client's session protocol does not carry them yet.
62. llInstantMessage, llLoadURL and llMapDestination reach a person only while they are in this region (nothing is stored or routed through the grid for someone elsewhere or offline). llMapDestination always goes to the object's owner, not to whoever touched it.
63. llInstantMessage holds its script for 2 s, llLoadURL and llRezObject for 0.1 s, as Second Life does.
64. llGiveInventory gives only what may be copied (a no-copy item is not moved out of the prim), and to another owner only what may be transferred, with the next-owner permissions applied. A person receives the item straight into the matching system folder with a message from the object saying so; there is no offer to accept or decline. Given to an object, it must be one of the same owner's in this region. llGiveInventoryList is not answered. (Superseded in part by 76 and 77.)
65. llRezObject and llRezAtRoot both put the object's root at the position given (llRezObject does not centre the linkset), within 10 m, where the owner may build. A no-copy object leaves the contents. Failures are silent. The object is made when the tick's scripts have run, and kept by the next scene save.
66. Scripts may rez 120 objects a minute across the region; past that, rezzes are dropped and logged once. This is the only guard against a script that rezzes copies of itself.
67. llGetStartParameter answers the number given to llRezObject until the region restarts; it is not saved with the object.
68. Sensors see at most the 16 nearest within 96 m. ACTIVE is an object that is physical or scripted, PASSIVE is the rest, SCRIPTED is one with a script in any of its prims; only whole objects (their roots) are sensed, never what is worn, and a worn sensor never senses its wearer. AGENT matches the legacy name.
69. llSensorRepeat looks first after one interval, no oftener than every 0.2 s, and does not survive a region restart or a crossing (unlike a timer); llResetScript does not clear it, llSensorRemove does.
70. llCastRay takes every prim and avatar as its box (turned as the prim is), not its true shape, and the land's normal is always straight up. A ray that starts inside a box does not hit it. Attachments are never hit. RC_DETECT_PHANTOM, RC_REJECT_TYPES, RC_DATA_FLAGS and RC_MAX_HITS are honoured.
71. Collision events (collision_start and kin, land_collision, llVolumeDetect, llCollisionFilter) are not built: the physics layer reports no contacts yet, and they are best done with vehicles.
72. llSetTextureAnim is saved with the prim, as particles are; a mode without ANIM_ON clears it.
73. Linkset data is held on the root prim and saved with the object (restart, take, rez, crossing), 131072 bytes in all, a protected value costing 32 more. It is not carried over when prims are linked or unlinked: the new root starts with what it had. Patterns are ECMAScript regular expressions; a broken pattern finds nothing. A protected name's value is not told in the linkset_data event.
74. (Superseded by 81.) llHTTPRequest is not built: a script fetching any address from the region's own machine can reach the grid's internal services, so it needs an egress rule decided first (see the open questions).
75. llGetEnv answers sim_channel ("Homeworldz"), sim_version, dynamic_pathfinding ("disabled") and region_size_x/y; every other name is an empty string rather than a made-up value.
76. llGiveInventory hands over what may not be copied instead of copying it: the item leaves the prim's contents once the recipient has it. To someone other than the owner it must still be transferable.
77. llGiveInventoryList gives copies only, skipping what may not be copied or passed on, at most 255 items. To a person it makes a new folder at the top of their inventory (name cut to 63 bytes), shows it to their viewer if they are in the region, and holds the script 3 s. To an object it adds the items to that object's contents, and it must be one of the same owner's here.
78. llSetTouchText is cut to 9 bytes and llPassTouches takes PASS_IF_NOT_HANDLED, PASS_ALWAYS or PASS_NEVER; both are saved with the prim by the next scene save. llPassCollisions waits for collision events.
79. llRequestPermissions now asks by dialog (ScriptQuestion) when the permission does not come unasked. Only PERMISSION_TRIGGER_ANIMATION and PERMISSION_CHANGE_LINKS exist; any other bit asked for is dropped. PERMISSION_CHANGE_LINKS is only ever asked of the owner. The avatar must be in the region to be asked, a request left unanswered stays pending until the script asks again, and a refusal raises run_time_permissions(0). Standing from a seat now takes back only the animation permission that sitting gave.
80. llCreateLink, llBreakLink and llBreakAllLinks need PERMISSION_CHANGE_LINKS from the owner, and both objects must be the owner's, modifiable and not worn. Roots must be within 54 m and the result at most 256 prims; llCreateLink holds the script 1 s. Links change after the tick's scripts have run, every prim concerned hears changed(CHANGED_LINK), and link numbers follow the region's own order (root, then children by id) rather than Second Life's newest-is-link-2. When the root is unlinked, the next prim in order becomes the root of the rest. Seated avatars are not considered.
81. llHTTPRequest follows the region's settings: `region.script_http_allow` names the hosts scripts may reach ("example.com", "*.example.com" for the hosts beneath it, "*" for any), and with none named no request is sent. `region.script_http_reject_local` (on unless set to false) refuses any address that is not a public one. That is judged on the address each connection is about to be made to, not by a lookup beforehand, so a public name that resolves inward, or that changes its answer between a check and the connection, is refused all the same; no cache of lookups is kept beyond the transfer library's own. Redirects are followed by the region (five at most), each put to the allow list again. A refused or failed request answers http_response with status 499 and a line saying why.
82. llHTTPRequest limits: 25 requests in 20 s for each object (past that NULL_KEY, nothing sent), 32 in flight for the region with the rest waiting, 10 s to connect and 60 s in all, a response body of 2048 bytes unless HTTP_BODY_MAXLENGTH says otherwise (16384 at most), eight custom headers. Methods are GET, POST, PUT, DELETE, PATCH and HEAD. The region sends the X-SecondLife-* headers (Shard "Homeworldz", Region, Object-Name, Object-Key, Owner-Key, Owner-Name when the owner is here, Local-Position, Local-Velocity) and a script may not set them. A request in flight is lost when its object crosses to another region or the region restarts. HTTP_VERBOSE_THROTTLE and HTTP_EXTENDED_ERROR are accepted and ignored. llRequestURL (HTTP in) is not built.
83. llSignRSA and llVerifyRSA take PEM keys ("BEGIN PRIVATE KEY" or "BEGIN RSA PRIVATE KEY"; "BEGIN PUBLIC KEY") and the digests sha1, sha224, sha256, sha384 and sha512, with PKCS#1 v1.5 padding. Anything else signs as an empty string and verifies as FALSE.
84. `region.script_http_https_only` (off unless set to true) refuses a plain http address and a redirect to one, answering 499. It is off by default because existing LSL scripts commonly name http addresses.
85. (User's decision, revising 81.) A region that does not set `region.script_http_allow` lets scripts reach any host, over http or https; setting it empty reaches nothing. `region.script_http_reject_local` stays on by default, so an unconfigured region still refuses loopback and private addresses. The Homeworldz-hosted regions are set apart in their own settings: Welcome reaches nothing, Sandbox any host over http or https, the rest any host over https only.
86. (User's decision.) `region.script_http_require_post_quantum` (off unless set to true) holds every script request to TLS 1.3 with a post-quantum hybrid key exchange (X25519MLKEM768, SecP256r1MLKEM768 or SecP384r1MLKEM1024) and refuses plain http with it. A server that offers none of those answers 499, and so does every request on a build whose TLS library cannot be held to the list (anything but OpenSSL, which today means the Windows build): refusing is preferred to connecting classically while the setting says otherwise. Only the key exchange is post-quantum; certificates are still signed classically.
87. A prim's scripts hear changed(CHANGED_COLOR, CHANGED_SHAPE, CHANGED_SCALE or CHANGED_TEXTURE) when a script or a viewer's edit changes it, in that prim only and only when the value really differs. CHANGED_TEXTURE covers the texture, its repeats, offsets and rotation, shine, bump and mapping; glow, full bright and hover text raise nothing, and a move or turn raises nothing.
