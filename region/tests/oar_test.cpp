// Region archives, built here and restored into data directories of their own.

#include "homeworldz/extra_params.h"
#include "homeworldz/oar_restore.h"

#include "homeworldz/object_asset.h"
#include "homeworldz/texture_entry.h"
#include "homeworldz/viewer_protocol.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace oar = homeworldz::oar;
using homeworldz::storage::RegionStorage;

int failures = 0;

#define CHECK(condition)                                                              \
    do {                                                                              \
        if (!(condition)) {                                                           \
            std::cerr << "line " << __LINE__ << ": " << #condition << std::endl;       \
            ++failures;                                                               \
        }                                                                             \
    } while (false)

// The reason a call is refused, or "" when it is not.
template <class Call>
std::string refusal(Call&& call) {
    try {
        call();
    } catch (const std::exception& error) {
        return error.what();
    }
    return {};
}

#define CHECK_REFUSED(call, reason)                                                          \
    do {                                                                                     \
        const auto why = refusal([&] { static_cast<void>(call); });                          \
        if (why.find(reason) == std::string::npos) {                                         \
            std::cerr << "line " << __LINE__ << ": refused with \"" << why << '"' << std::endl; \
            ++failures;                                                                      \
        }                                                                                    \
    } while (false)

const std::string owner = "aaaaaaaa-0000-4000-8000-000000000001";
const std::string foreign_owner = "bbbbbbbb-0000-4000-8000-000000000002";
const std::string foreign_creator = "cccccccc-0000-4000-8000-000000000003";
const std::string local_creator = "dddddddd-0000-4000-8000-000000000004";
const std::string nobody = "00000000-0000-0000-0000-000000000000";
const std::string texture_id = "11111111-1111-4111-8111-111111111111";
const std::string face_texture_id = "11111111-1111-4111-8111-222222222222";
const std::string script_id = "22222222-2222-4222-8222-222222222222";
const std::string notecard_id = "33333333-3333-4333-8333-333333333333";
const std::string inner_object_id = "44444444-4444-4444-8444-444444444444";
const std::string mesh_id = "55555555-5555-4555-8555-555555555555";
const std::string sound_id = "66666666-6666-4666-8666-666666666666";
const std::string bytecode_id = "77777777-7777-4777-8777-777777777777";
const std::string absent_id = "99999999-9999-4999-8999-999999999999";
const std::string root_id = "e0000000-0000-4000-8000-000000000001";

struct File {
    std::string name;
    std::string data;
    char type{'0'};
};

void put_octal(std::string& header, std::size_t at, std::size_t digits, std::uint64_t value) {
    for (std::size_t index = digits; index-- > 0; value >>= 3)
        header[at + index] = static_cast<char>('0' + (value & 7));
}

std::string tar(const std::vector<File>& files) {
    std::string result;
    const auto add = [&](const std::string& name, const std::string& data, char type) {
        std::string header(512, '\0');
        name.copy(header.data(), 100);
        put_octal(header, 100, 7, 0777);
        put_octal(header, 124, 11, data.size());
        put_octal(header, 136, 11, 0);
        header[156] = type;
        header.replace(148, 8, 8, ' ');
        std::uint64_t sum = 0;
        for (const char c : header) sum += static_cast<unsigned char>(c);
        put_octal(header, 148, 6, sum);
        header[154] = '\0';
        result += header + data;
        result.append((512 - data.size() % 512) % 512, '\0');
    };
    for (const auto& file : files) {
        // The way both servers write a name that does not fit.
        if (file.name.size() > 100) add("././@LongLink", file.name, 'L');
        add(file.name, file.data, file.type);
    }
    result.append(1024, '\0');
    return result;
}

void write_gzip(const fs::path& path, const std::string& data) {
#ifdef _WIN32
    auto* file = gzopen_w(path.c_str(), "wb");
#else
    auto* file = gzopen(path.c_str(), "wb");
#endif
    if (!file) throw std::runtime_error("cannot write the test's archive");
    for (std::size_t at = 0; at < data.size();) {
        const auto wrote = gzwrite(file, data.data() + at,
                                   static_cast<unsigned>((std::min)(data.size() - at, std::size_t{1} << 20)));
        if (wrote <= 0) throw std::runtime_error("cannot write the test's archive");
        at += static_cast<std::size_t>(wrote);
    }
    gzclose(file);
}

std::string base64(const std::vector<std::byte>& bytes) {
    constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    for (std::size_t at = 0; at < bytes.size(); at += 3) {
        std::uint32_t group = 0;
        for (std::size_t index = 0; index < 3; ++index)
            group = group << 8 | (at + index < bytes.size() ? std::to_integer<std::uint32_t>(bytes[at + index]) : 0);
        for (std::size_t index = 0; index < 4; ++index)
            result.push_back(at + index > bytes.size() ? '=' : digits[group >> (18 - 6 * index) & 63]);
    }
    return result;
}

std::vector<std::byte> raw(const std::string& id) {
    const auto parsed = homeworldz::viewer::parse_uuid(id).value();
    return {parsed.begin(), parsed.end()};
}

// The default texture on every face but the third.
std::vector<std::byte> two_textures() {
    homeworldz::texture_entry::Entry entry{};
    for (std::size_t field = 0; field < entry.size(); ++field) {
        entry[field].fallback.assign(homeworldz::texture_entry::field_widths[field], std::byte{});
        entry[field].present = true;
    }
    entry[homeworldz::texture_entry::texture].fallback = raw(texture_id);
    homeworldz::texture_entry::set_face(entry, homeworldz::texture_entry::texture, 2, raw(face_texture_id));
    return homeworldz::texture_entry::encode(entry);
}

std::string guid(const std::string& name, const std::string& id) {
    return '<' + name + "><Guid>" + id + "</Guid></" + name + '>';
}
std::string uuid(const std::string& name, const std::string& id) {
    return '<' + name + "><UUID>" + id + "</UUID></" + name + '>';
}
std::string vector(const std::string& name, double x, double y, double z) {
    return '<' + name + "><X>" + std::to_string(x) + "</X><Y>" + std::to_string(y) + "</Y><Z>" +
        std::to_string(z) + "</Z></" + name + '>';
}
std::string rotation(const std::string& name, double x, double y, double z, double w) {
    return '<' + name + "><X>" + std::to_string(x) + "</X><Y>" + std::to_string(y) + "</Y><Z>" +
        std::to_string(z) + "</Z><W>" + std::to_string(w) + "</W></" + name + '>';
}

std::string item(const std::string& name, const std::string& id, const std::string& asset, int type,
                 int kind) {
    return "<TaskInventoryItem>" + guid("AssetID", asset) +
        "<BasePermissions>647168</BasePermissions><CreationDate>1200000000</CreationDate>" +
        guid("CreatorID", foreign_creator) +
        "<Description>in the prim</Description><EveryonePermissions>0</EveryonePermissions>"
        "<Flags>0</Flags>" + guid("GroupID", nobody) + "<GroupPermissions>0</GroupPermissions><InvType>" +
        std::to_string(kind) + "</InvType>" + guid("ItemID", id) + guid("LastOwnerID", foreign_owner) +
        "<Name>" + name + "</Name><NextPermissions>581632</NextPermissions>" +
        guid("OwnerID", foreign_owner) +
        "<CurrentPermissions>647168</CurrentPermissions><Type>" + std::to_string(type) +
        "</Type></TaskInventoryItem>";
}

struct Prim {
    std::string id = root_id;
    std::string name = "Root";
    std::string contents{};
    std::string flags = "None";
    std::string shape_extra{};
    std::string extra{};
    double x = 128, y = 64, z = 25;
    double offset_x = 0, offset_y = 0, offset_z = 0;
    std::array<double, 4> turn{0, 0, 0, 1};
    int link = 0;
    std::string base_mask = "647168"; // everything, Export included
    std::string code = "9";
    std::string path = "16";
};

std::string part(const Prim& prim) {
    return "<SceneObjectPart xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">" +
        guid("CreatorID", foreign_creator) + guid("FolderID", prim.id) +
        "<InventorySerial>3</InventorySerial><TaskInventory>" + prim.contents + "</TaskInventory>" +
        guid("UUID", prim.id) + "<LocalId>7</LocalId><Name>" + prim.name +
        "</Name><Material>1</Material><PassTouches>false</PassTouches>" +
        vector("GroupPosition", prim.x, prim.y, prim.z) +
        vector("OffsetPosition", prim.offset_x, prim.offset_y, prim.offset_z) +
        rotation("RotationOffset", prim.turn[0], prim.turn[1], prim.turn[2], prim.turn[3]) +
        "<Description>a &lt;prim&gt; &amp; caf\xC3\xA9 &#x263A;</Description>"
        "<LinkNum>" + std::to_string(prim.link) + "</LinkNum><ClickAction>1</ClickAction><Shape>"
        "<ProfileCurve>1</ProfileCurve><TextureEntry>" + base64(two_textures()) + "</TextureEntry>"
        "<PathBegin>100</PathBegin><PathCurve>" + prim.path + "</PathCurve><PathEnd>200</PathEnd>"
        "<PathScaleX>150</PathScaleX><PathScaleY>100</PathScaleY><PathTwist>-50</PathTwist>"
        "<PathTaperX>-7</PathTaperX><PCode>" + prim.code + "</PCode><ProfileHollow>25000</ProfileHollow>"
        "<ProfileShape>Square</ProfileShape><HollowShape>Same</HollowShape>" + prim.shape_extra +
        "</Shape>" + vector("Scale", 1.5, 2, 0.25) +
        "<CreationDate>1234567890</CreationDate>" + guid("GroupID", nobody) +
        guid("OwnerID", foreign_owner) + guid("LastOwnerID", foreign_owner) + "<BaseMask>" +
        prim.base_mask + "</BaseMask><OwnerMask>" + prim.base_mask +
        "</OwnerMask><GroupMask>0</GroupMask><EveryoneMask>0</EveryoneMask>"
        "<NextOwnerMask>581632</NextOwnerMask><Flags>" + prim.flags + "</Flags>" + prim.extra +
        "</SceneObjectPart>";
}

std::string later_form(const std::string& root, const std::string& others = {}) {
    return "<?xml version=\"1.0\" encoding=\"utf-16\"?>\n<SceneObjectGroup>" + root + "<OtherParts>" +
        others + "</OtherParts></SceneObjectGroup>";
}
std::string earlier_form(const std::string& root, const std::string& other) {
    return "<SceneObjectGroup><RootPart>" + root + "</RootPart><OtherParts><Part>" + other +
        "</Part></OtherParts></SceneObjectGroup>";
}

std::string control(const std::string& size = "256,256") {
    return "<?xml version=\"1.0\"?><archive major_version=\"0\" minor_version=\"8\"><creation_info>"
           "<datetime>1</datetime></creation_info><region_info><is_megaregion>False</is_megaregion>"
           "<size_in_meters>" + size + "</size_in_meters></region_info></archive>";
}

std::string heights(int width, int height, float base = 20.0F) {
    std::string result(static_cast<std::size_t>(width * height) * 4, '\0');
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const auto bits = std::bit_cast<std::uint32_t>(base + static_cast<float>(x) / 100 +
                                                           static_cast<float>(y) / 10);
            for (std::size_t index = 0; index < 4; ++index)
                result[static_cast<std::size_t>(y * width + x) * 4 + index] =
                    static_cast<char>(bits >> (8 * index));
        }
    return result;
}

std::string land(const std::string& name, int cells_x, int cells_y, int west, int east,
                 const std::string& more = {}) {
    const auto map = homeworldz::parcel::ParcelSet::rectangle_bitmap(
        cells_x, cells_y, west * 4, 0, east * 4, cells_y * 4);
    std::vector<std::byte> bytes;
    for (const auto byte : map) bytes.push_back(static_cast<std::byte>(byte));
    return "<?xml version=\"1.0\"?><LandData><Area>1</Area><AuthBuyerID>" + foreign_owner +
        "</AuthBuyerID><Category>3</Category><ClaimDate>5</ClaimDate><GlobalID>" + root_id +
        "</GlobalID><GroupID>" + nobody + "</GroupID><IsGroupOwned>False</IsGroupOwned><Bitmap>" +
        base64(bytes) + "</Bitmap><Description>land</Description><Flags>"
        // fly, for sale, landmarks, create, ban list
        "1101</Flags><LandingType>1</LandingType><Name>" + name + "</Name><LocalID>9</LocalID><OwnerID>" +
        foreign_owner + "</OwnerID><SalePrice>100</SalePrice><SnapshotID>" + texture_id +
        "</SnapshotID><MusicURL>http://music.example/stream</MusicURL><UserLocation>&lt;10, 20.5, 30&gt;"
        "</UserLocation><UserLookAt>&lt;0, 1, 0&gt;</UserLookAt><ParcelAccessList>"
        "<ParcelAccessEntry><AgentID>" + foreign_creator + "</AgentID><Time>0</Time><AccessList>2</AccessList>"
        "</ParcelAccessEntry><ParcelAccessEntry><AgentID>" + foreign_owner +
        "</AgentID><Time>0</Time><AccessList>1</AccessList></ParcelAccessEntry></ParcelAccessList>" + more +
        "</LandData>";
}

const std::string settings =
    "<RegionSettings><General><AllowDamage>False</AllowDamage></General><GroundTextures><Texture1>" +
    texture_id + "</Texture1><Texture2>abb783e6-3e93-26c0-248a-247666855da3</Texture2><Texture3>" +
    absent_id + "</Texture3><Texture4>" + nobody + "</Texture4><ElevationLowSW>1</ElevationLowSW>"
    "<ElevationLowNW>2</ElevationLowNW><ElevationLowSE>3</ElevationLowSE><ElevationLowNE>4</ElevationLowNE>"
    "<ElevationHighSW>51</ElevationHighSW><ElevationHighNW>52</ElevationHighNW>"
    "<ElevationHighSE>53</ElevationHighSE><ElevationHighNE>54</ElevationHighNE></GroundTextures><Terrain>"
    "<WaterHeight>17.5</WaterHeight><TerrainRaiseLimit>40</TerrainRaiseLimit>"
    "<TerrainLowerLimit>-30</TerrainLowerLimit><UseEstateSun>False</UseEstateSun><FixedSun>True</FixedSun>"
    "<SunPosition>12</SunPosition></Terrain></RegionSettings>";

const std::string script = "// uses " + texture_id + " and " + absent_id + "\ndefault { }\n";

std::vector<File> assets() {
    const auto inner = later_form(part({.id = "e0000000-0000-4000-8000-0000000000aa", .name = "Inner",
        .contents = item("inner script", "e1000000-0000-4000-8000-0000000000bb", script_id, 10, 10)}));
    return {
        {"assets/" + texture_id + "_texture.jp2", "picture one"},
        {"assets/" + face_texture_id + "_texture.jp2", "picture two"},
        {"assets/" + script_id + "_script.lsl", script},
        {"assets/" + notecard_id + "_notecard.txt", "Linden text version 2 " + texture_id},
        {"assets/" + inner_object_id + "_object.xml", inner},
        {"assets/" + mesh_id + "_mesh.llmesh", "mesh bytes"},
        {"assets/" + sound_id + "_sound.ogg", "sound bytes"},
        {"assets/" + bytecode_id + "_bytecode.lso", "compiled"}};
}

std::vector<File> whole_region() {
    auto files = assets();
    Prim root;
    root.contents = item("script", "e1000000-0000-4000-8000-000000000001", script_id, 10, 10) +
        item("notecard", "e1000000-0000-4000-8000-000000000002", notecard_id, 7, 7) +
        item("object", "e1000000-0000-4000-8000-000000000003", inner_object_id, 6, 6) +
        item("absent script", "e1000000-0000-4000-8000-000000000004", absent_id, 10, 10);
    root.turn = {0, 0, -std::sqrt(0.5), -std::sqrt(0.5)}; // a quarter turn, written with w negative
    root.extra = uuid("Sound", sound_id) + "<SoundGain>0.5</SoundGain><SoundFlags>1</SoundFlags>"
        "<SoundRadius>12</SoundRadius><Text>hello&#10;there</Text><Color><R>255</R><G>128</G><B>0</B>"
        "<A>200</A></Color><SitName>Rest</SitName><TouchName>Poke</TouchName>" +
        vector("SitTargetPosition", 0, 0, 0.5) + rotation("SitTargetOrientation", 0, 0, 0, 1) +
        "<ScriptAccessPin>5</ScriptAccessPin>" + vector("AngularVelocity", 0, 0, 1.25);
    Prim second{.id = "e0000000-0000-4000-8000-000000000002", .name = "Second", .offset_x = 1, .link = 2};
    second.shape_extra = "<SculptEntry>true</SculptEntry>" + guid("SculptTexture", mesh_id) +
        "<SculptType>5</SculptType><FlexiEntry>true</FlexiEntry>";
    // A light in the block viewers read, and one written out in its parts.
    const std::vector<std::byte> lamp{std::byte{1}, std::byte{0x20}, {}, std::byte{16}, {}, {}, {},
        std::byte{255}, std::byte{128}, {}, std::byte{204}, {}, {}, std::byte{0x20}, std::byte{0x41},
        {}, {}, {}, {}, {}, {}, std::byte{0x40}, std::byte{0x3F}};
    root.shape_extra = "<ExtraParams>" + base64(lamp) + "</ExtraParams><LightEntry>true</LightEntry>";
    Prim third{.id = "e0000000-0000-4000-8000-000000000003", .name = "Third", .offset_y = 1, .link = 3};
    third.path = "128";
    third.shape_extra = "<FlexiSoftness>3</FlexiSoftness><FlexiTension>0.5</FlexiTension><FlexiDrag>1</FlexiDrag>"
        "<FlexiGravity>0.3</FlexiGravity><FlexiWind>1.5</FlexiWind><FlexiForceX>0.5</FlexiForceX>"
        "<FlexiForceY>-1</FlexiForceY><FlexiForceZ>0</FlexiForceZ><FlexiEntry>true</FlexiEntry>"
        "<LightColorR>1</LightColorR><LightColorG>0.5</LightColorG><LightColorB>0</LightColorB>"
        "<LightIntensity>0.8</LightIntensity><LightRadius>10</LightRadius><LightCutoff>0</LightCutoff>"
        "<LightFalloff>0.75</LightFalloff><LightEntry>true</LightEntry>";
    files.insert(files.begin(), {"archive.xml", control()});
    // Out of link order, as they may be written.
    files.push_back({"objects/Root_128-064-025__" + root_id + ".xml",
                     later_form(part(root), part(third) + part(second))});
    files.push_back({"objects/earlier.xml",
        earlier_form(part({.id = "e0000000-0000-4000-8000-000000000011", .name = "Old root",
                           .flags = "Physics Phantom", .base_mask = "2147483647"}),
                     part({.id = "e0000000-0000-4000-8000-000000000012", .name = "Old child", .link = 2}))});
    files.push_back({"objects/tree.xml", later_form(part({.id = "e0000000-0000-4000-8000-000000000021",
                                                         .name = "Tree",
                                                         .shape_extra = "<State>17</State>",
                                                         .code = "111"}))});
    files.push_back({"objects/odd.xml", later_form(part({.id = "e0000000-0000-4000-8000-000000000023",
                                                        .code = "47"}))});
    files.push_back({"objects/outside.xml", later_form(part({.id = "e0000000-0000-4000-8000-000000000022",
                                                            .x = 300}))});
    files.push_back({"objects/broken.xml", "<SceneObjectGroup><SceneObjectPart>"});
    files.push_back({"terrains/Somewhere.r32", heights(256, 256)});
    files.push_back({"landdata/one.xml", land("West", 64, 64, 0, 32)});
    files.push_back({"landdata/two.xml", land("Middle", 64, 64, 24, 48)});
    files.push_back({"settings/Somewhere.xml", settings});
    return files;
}

struct Fixture {
    fs::path root;
    int count{};
    fs::path archive(const std::vector<File>& files) {
        const auto path = root / ("archive-" + std::to_string(++count) + ".oar");
        write_gzip(path, tar(files));
        return path;
    }
    fs::path region() const { return root / ("region-" + std::to_string(count)); }
};

const homeworldz::scene::Entity* named(const homeworldz::scene::Scene& scene, const std::string& name) {
    for (const auto& [id, entity] : scene.entities())
        if (entity.name == name) return &entity;
    return nullptr;
}

const oar::PlannedAsset* planned(const oar::Plan& plan, const std::string& original) {
    for (const auto& asset : plan.assets)
        if (asset.original_id == original) return &asset;
    return nullptr;
}

std::string text(const std::vector<std::byte>& bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// Every file of a directory but the database's own, and what each holds.
std::map<std::string, std::string> contents(const fs::path& directory) {
    std::map<std::string, std::string> result;
    for (const auto& entry : fs::recursive_directory_iterator(directory)) {
        if (!entry.is_regular_file() || entry.path().filename().string().starts_with("region.db")) continue;
        std::ifstream input(entry.path(), std::ios::binary);
        result[fs::relative(entry.path(), directory).generic_string()] =
            {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
    return result;
}

bool near(double left, double right) { return std::abs(left - right) < 1.0e-4; }

oar::Options for_owner() {
    oar::Options options;
    options.owner_id = owner;
    return options;
}

void restores_everything(Fixture& fixture) {
    const auto archive = fixture.archive(whole_region());
    const auto data = fixture.region();
    auto options = for_owner();
    options.people[foreign_creator] = local_creator;
    const auto plan = oar::read_oar(archive, options);
    CHECK(plan.report.objects == 3);
    CHECK(plan.report.prims == 6);
    CHECK(plan.report.items == 3);
    CHECK(plan.report.scripts == 1);
    CHECK(plan.report.assets == 7); // all but the bytecode
    CHECK(plan.report.missing_assets.contains(absent_id));
    CHECK(!plan.report.dropped.contains("flexible path") && !plan.report.dropped.contains("light"));
    CHECK(plan.report.dropped.at("script access pin") == 1);
    const auto left_out = [&](const std::string& what) {
        return std::any_of(plan.report.skipped.begin(), plan.report.skipped.end(), [&](const auto& line) {
            return line.find(what) != std::string::npos;
        });
    };
    CHECK(left_out("bytecode"));
    CHECK(left_out("odd.xml: it is not a prim"));
    CHECK(left_out("outside.xml: it stands outside"));
    CHECK(left_out("broken.xml: XML"));
    CHECK(left_out("absent script"));
    CHECK(plan.report.skipped.size() == 5);
    CHECK(!fs::exists(data)); // reading writes nothing

    const auto backup = oar::restore(data, archive, options, plan);
    CHECK(fs::exists(backup / "provenance.json"));
    CHECK(!fs::exists(data / "oar-stage"));
    CHECK(!fs::exists(data / "oar-unfinished"));

    const RegionStorage region(data);
    homeworldz::scene::Scene scene;
    CHECK(region.load_snapshot(scene));
    CHECK(scene.size() == 6);
    const auto* tree = named(scene, "Tree");
    CHECK(tree && tree->plant == 111 && tree->species == 17 && tree->owner_id == owner);
    const auto* root = named(scene, "Root");
    const auto* second = named(scene, "Second");
    const auto* third = named(scene, "Third");
    CHECK(root && second && third);
    if (!root || !second || !third) return;
    CHECK(root->object_id != root_id && root->object_id.size() == 36);
    CHECK(root->owner_id == owner);
    CHECK(root->creator_id == local_creator);
    CHECK(root->description == "a <prim> & caf\xC3\xA9 \xE2\x98\xBA");
    CHECK(near(root->position.x, 128) && near(root->position.y, 64) && near(root->position.z, 25));
    CHECK(near(root->rotation.z, std::sqrt(0.5)));
    CHECK(near(root->scale.x, 1.5) && near(root->scale.z, 0.25));
    CHECK(root->material == 1);
    CHECK(root->path_begin == 100 && root->path_end == 200 && root->path_scale_x == 150);
    CHECK(root->path_twist == static_cast<std::uint8_t>(-50));
    CHECK(root->path_taper_x == static_cast<std::uint8_t>(-7));
    CHECK(root->profile_hollow == 25000);
    CHECK(root->creation_date == 1234567890);
    CHECK(root->hover_text == "hello\nthere");
    CHECK((root->hover_color == std::array<std::uint8_t, 4>{255, 128, 0, 200}));
    CHECK(root->sit_text == "Rest" && root->touch_text == "Poke");
    CHECK(near(root->sit_target_position.z, 0.5));
    CHECK(near(root->omega.z, 1.25));
    CHECK(root->click_action == 1);
    CHECK(root->sound_id == planned(plan, sound_id)->id && near(root->sound_gain, 0.5));
    CHECK(root->base_permissions == homeworldz::scene::permission_creator);

    CHECK(second->parent_id == root->id && third->parent_id == root->id);
    CHECK(second->id < third->id);
    CHECK(near(second->local_position.x, 1) && near(third->local_position.y, 1));
    // Turned a quarter, the child on the root's x stands on the world's y.
    CHECK(near(second->position.x, 128) && near(second->position.y, 65));
    const homeworldz::extra_params::Light lamp{{255, 128, 0, 204}, 10.0, 0.0, 0.75};
    CHECK(root->light == homeworldz::extra_params::pack(lamp) && root->plant == 0);
    CHECK(third->light == homeworldz::extra_params::pack(lamp));
    CHECK(third->flexible == homeworldz::extra_params::pack(
        homeworldz::extra_params::Flexible{3, 0.5, 1.0, 0.3, 1.5, {0.5, -1.0, 0.0}}));
    CHECK(homeworldz::scene::is_flexible(*third));
    // One said to be flexible whose path is not is kept as said, and stays solid.
    CHECK(!second->flexible.empty() && homeworldz::scene::has_solid_shape(*second));
    CHECK(second->sculpt_type == 5 && second->sculpt_id == planned(plan, mesh_id)->id);

    const auto textures = homeworldz::asset::texture_entry_texture_ids(root->texture_entry);
    CHECK(textures.size() == 2);
    CHECK(textures.front() == planned(plan, texture_id)->id);
    CHECK(textures.back() == planned(plan, face_texture_id)->id);
    CHECK(text(region.read_asset(textures.front())) == "picture one");
    CHECK(region.find_asset(textures.front())->creator_id == nobody);

    CHECK(root->task_inventory.size() == 3);
    for (const auto& item : root->task_inventory) {
        CHECK(item.owner_id == owner && item.creator_id == local_creator);
        CHECK(region.find_asset(item.asset_id).has_value());
        CHECK((item.base_permissions & homeworldz::scene::permission_export) != 0);
    }
    const auto source = text(region.read_asset(root->task_inventory[0].asset_id));
    CHECK(source.size() == script.size());
    CHECK(source.find(planned(plan, texture_id)->id) != std::string::npos);
    CHECK(source.find(texture_id) == std::string::npos);
    CHECK(source.find(absent_id) != std::string::npos);
    const auto inner = homeworldz::asset::parse_linkset_asset(
        region.read_asset(root->task_inventory[2].asset_id));
    CHECK(inner && inner->root.name == "Inner" && inner->root.creator_id == local_creator);
    CHECK(inner && inner->root.task_inventory.size() == 1 &&
          inner->root.task_inventory[0].asset_id == planned(plan, script_id)->id);

    const auto* old = named(scene, "Old root");
    const auto* old_child = named(scene, "Old child");
    CHECK(old && old_child && old_child->parent_id == old->id);
    CHECK(old && old->physical && old->phantom);
    // Every bit set is not a grant of Export.
    CHECK(old && old->base_permissions == homeworldz::scene::permission_all);

    const auto ground = homeworldz::terrain::load_state(data / "terrain.f32");
    CHECK(ground && near((*ground)[3 * 256 + 50], 20.8));
    CHECK(homeworldz::terrain::load_state(data / "revert.f32") != nullptr);

    const auto parcels = region.load_parcels();
    CHECK(parcels && parcels->size() == 3);
    if (parcels && parcels->size() == 3) {
        const auto& west = parcels->at(0);
        CHECK(west.name == "West" && west.area(64, 64) == 32 * 64 * 16);
        CHECK(parcels->at(1).area(64, 64) == 16 * 64 * 16); // what West had not taken
        CHECK(parcels->at(2).area(64, 64) == 16 * 64 * 16); // what nobody had
        CHECK(west.owner_id == owner && west.global_id != root_id);
        CHECK((west.flags & homeworldz::parcel::flag_for_sale) == 0);
        CHECK((west.flags & homeworldz::parcel::flag_use_ban_list) != 0);
        CHECK(west.sale_price == 0 && west.auth_buyer_id.empty());
        CHECK(west.landing_type == 1 && near(west.user_location.y, 20.5));
        CHECK(west.snapshot_id == planned(plan, texture_id)->id);
        CHECK(west.access.size() == 1 && west.access[0].agent_id == local_creator &&
              west.access[0].flags == homeworldz::parcel::access_ban);
    }
    std::array<std::string, 4> layers;
    std::array<float, 4> start{}, range{};
    CHECK(region.load_terrain_settings(layers, start, range));
    CHECK(layers[0] == planned(plan, texture_id)->id);
    CHECK(layers[1] == "abb783e6-3e93-26c0-248a-247666855da3");
    CHECK(layers[2] == homeworldz::terrain::layer_assets[2]);
    CHECK(start[1] == 2.0F && range[2] == 53.0F);
    const auto stored = region.load_region_settings();
    CHECK(stored && near(stored->water_height, 17.5) && stored->fixed_sun && !stored->use_estate_sun);
}

void unknown_people_stay_unknown(Fixture& fixture) {
    const auto archive = fixture.archive(whole_region());
    const auto plan = oar::read_oar(archive, for_owner());
    for (const auto& entity : plan.entities) {
        CHECK(entity.creator_id == nobody);
        for (const auto& item : entity.task_inventory) CHECK(item.creator_id == nobody);
    }
    CHECK(plan.provenance.find(foreign_creator) != std::string::npos);
    CHECK(plan.provenance.find(root_id) != std::string::npos);
    for (const auto& parcel : plan.parcels) CHECK(parcel.access.empty());
    // The same archive read again gives each asset the same id and bytes, and
    // reading it for somebody else gives the rewritten ones another id.
    const auto again = oar::read_oar(archive, for_owner());
    auto other_options = for_owner();
    other_options.owner_id = local_creator;
    const auto other = oar::read_oar(archive, other_options);
    for (std::size_t index = 0; index < plan.assets.size(); ++index) {
        CHECK(plan.assets[index].id == again.assets[index].id);
        CHECK(plan.assets[index].sha256 == again.assets[index].sha256);
        CHECK((plan.assets[index].id == other.assets[index].id) == !plan.assets[index].entry.empty());
    }
}

void admitted_creators_keep_their_ids(Fixture& fixture) {
    auto entries = whole_region();
    entries.push_back({"userlist.txt", foreign_owner + " Some Owner\r\n" + foreign_creator + " Curt Halberd\r\n"});
    const auto archive = fixture.archive(entries);
    const auto unnamed = oar::read_oar(archive, for_owner());
    CHECK(unnamed.report.creators.size() == 1); // the owner made nothing
    const auto& creator = unnamed.report.creators.at(foreign_creator);
    CHECK(creator.name == "Curt Halberd");
    CHECK(creator.things > 8); // the five prims, their items, and what is inside those
    CHECK(oar::creators_json(archive, unnamed.report).find("\"name\":\"Curt Halberd\"") != std::string::npos);
    CHECK(std::none_of(unnamed.report.skipped.begin(), unnamed.report.skipped.end(), [](const auto& line) {
        return line.find("userlist") != std::string::npos;
    }));

    auto options = for_owner();
    options.creators = {foreign_creator};
    const auto plan = oar::read_oar(archive, options);
    for (const auto& entity : plan.entities) {
        CHECK(entity.creator_id == foreign_creator && entity.owner_id == owner);
        for (const auto& item : entity.task_inventory) CHECK(item.creator_id == foreign_creator);
    }
    // They are not let onto the land by it.
    for (const auto& parcel : plan.parcels) CHECK(parcel.access.empty());
    // What names them inside an asset makes it another asset.
    CHECK(std::any_of(plan.assets.begin(), plan.assets.end(), [&](const auto& asset) {
        return asset.entry.empty() && std::none_of(unnamed.assets.begin(), unnamed.assets.end(),
            [&](const auto& other) { return other.id == asset.id; });
    }));
}

void guards_what_is_there(Fixture& fixture) {
    const auto archive = fixture.archive(whole_region());
    const auto data = fixture.region();
    const auto options = for_owner();
    const auto plan = oar::read_oar(archive, options);
    {
        const RegionStorage running(data);
        CHECK(oar::region_running(data));
        CHECK_REFUSED(oar::restore(data, archive, options, plan), "running");
    }
    CHECK(!oar::region_running(data));
    {
        RegionStorage region(data);
        homeworldz::scene::Scene scene;
        const auto prim = scene.create("Mine", {1, 2, 3});
        scene.find(prim)->object_id = foreign_owner;
        scene.create("Somebody's avatar", {4, 5, 6});
        region.save_snapshot(scene);
        region.save_script_states({{foreign_owner, foreign_creator, "state"}});
        CHECK(homeworldz::terrain::save_state(data / "terrain.f32", homeworldz::terrain::Heightmap()));
    }
    CHECK(oar::scene_size(data) == 1);
    const auto before = contents(data);
    CHECK_REFUSED(oar::restore(data, archive, options, plan), "--replace");
    CHECK(contents(data) == before);

    auto merge = options;
    merge.merge = true;
    const auto merging = oar::read_oar(archive, merge);
    CHECK(!merging.terrain && merging.parcels.empty() && !merging.settings);
    oar::restore(data, archive, merge, merging);
    {
        RegionStorage region(data);
        homeworldz::scene::Scene scene;
        CHECK(region.load_snapshot(scene) && scene.size() == 8);
        const auto* second = named(scene, "Second");
        CHECK(second && scene.find(second->parent_id)->name == "Root");
        CHECK(!region.load_parcels());
        CHECK(region.take_script_states().size() == 1);
        region.save_script_states({{foreign_owner, foreign_creator, "state"}});
    }
    CHECK(contents(data).at("terrain.f32") == before.at("terrain.f32"));

    auto replace = options;
    replace.replace = true;
    oar::restore(data, archive, replace, plan);
    {
        RegionStorage region(data);
        homeworldz::scene::Scene scene;
        CHECK(region.load_snapshot(scene) && scene.size() == 7);
        CHECK(!named(scene, "Mine") && named(scene, "Somebody's avatar"));
        CHECK(region.take_script_states().empty());
        CHECK(region.load_parcels().has_value());
    }
    // Back past both, to exactly what was there.
    oar::undo(data);
    CHECK(oar::scene_size(data) == 7);
    oar::undo(data);
    CHECK(oar::scene_size(data) == 1);
    CHECK_REFUSED(oar::undo(data), "no restore");
    CHECK(contents(data).at("terrain.f32") == before.at("terrain.f32"));
    CHECK(!fs::exists(data / "revert.f32"));
    {
        RegionStorage region(data);
        CHECK(region.list_assets().empty());
        CHECK(!region.load_parcels());
        CHECK(region.take_script_states().size() == 1);
    }
}

// A failure while the new state is being put in place leaves the old one.
void failure_changes_nothing(Fixture& fixture) {
    const auto archive = fixture.archive(whole_region());
    const auto data = fixture.region();
    auto options = for_owner();
    options.replace = true;
    const auto plan = oar::read_oar(archive, options);
    {
        RegionStorage region(data);
        homeworldz::scene::Scene scene;
        scene.find(scene.create("Mine"))->object_id = foreign_owner;
        region.save_snapshot(scene);
    }
    // A directory where the last file to be replaced is first written, so that
    // the others have been replaced already when it fails.
    fs::create_directories(data / "terrain.rev.oar-tmp" / "in the way");
    const auto snapshot = contents(data).at("scene/snapshot.json");
    CHECK(!refusal([&] { oar::restore(data, archive, options, plan); }).empty());
    CHECK(contents(data).at("scene/snapshot.json") == snapshot);
    CHECK(!fs::exists(data / "terrain.f32") && !fs::exists(data / "revert.f32"));
    CHECK(!fs::exists(data / "oar-unfinished") && !fs::exists(data / "oar-stage"));
    CHECK(oar::scene_size(data) == 1);
    CHECK_REFUSED(oar::undo(data), "no restore");
    fs::remove_all(data / "terrain.rev.oar-tmp");

    // And an archive that is not the one that was read.
    write_gzip(archive, tar({{"archive.xml", control()}}));
    CHECK_REFUSED(oar::restore(data, archive, options, plan), "changed");
    CHECK(oar::scene_size(data) == 1);
}

void sizes(Fixture& fixture) {
    const auto wide = fixture.archive({{"archive.xml", control("512,256")},
        {"terrains/Wide.r32", heights(512, 256)}, {"landdata/a.xml", land("All", 128, 64, 0, 128)},
        {"objects/a.xml", later_form(part({.x = 300}))}});
    const auto plan = oar::read_oar(wide, for_owner());
    CHECK(plan.size_x == 512 && plan.size_y == 256);
    CHECK(plan.entities.size() == 1 && plan.parcels.size() == 1);
    const auto data = fixture.region();
    oar::restore(data, wide, for_owner(), plan);
    const auto ground = homeworldz::terrain::load_state(data / "terrain.f32", 512, 256);
    CHECK(ground && near((*ground)[10 * 512 + 500], 26));

    auto small = for_owner();
    small.size = {256, 256};
    CHECK_REFUSED(oar::read_oar(wide, small), "parcels are not");
    small.parcels = false;
    CHECK_REFUSED(oar::read_oar(wide, small), "terrain is not 256x256");
    small.terrain = false;
    CHECK(oar::read_oar(wide, small).entities.empty()); // outside it now
    small.size = {300, 256};
    CHECK_REFUSED(oar::read_oar(wide, small), "cannot be 300x256");

    // A region of another size than the archive.
    const auto square = fixture.archive({{"archive.xml", control()}});
    auto replace = for_owner();
    replace.replace = true;
    CHECK_REFUSED(oar::restore(data, square, replace, oar::read_oar(square, replace)), "--size");

    auto heights_with_a_hole = heights(256, 256);
    std::memcpy(heights_with_a_hole.data(), "\x00\x00\xC0\x7F", 4);
    CHECK_REFUSED(oar::read_oar(fixture.archive({{"archive.xml", control()},
        {"terrains/a.r32", heights_with_a_hole}}), for_owner()), "not a number");
    const auto deep = oar::read_oar(fixture.archive({{"archive.xml", control()},
        {"terrains/a.r32", heights(256, 256, -1000)}}), for_owner());
    CHECK((*deep.terrain)[0] == 0.0F);

    std::string old_raw(256 * 256 * 13, '\0');
    old_raw[0] = 40;           // the north-west corner comes first
    old_raw[1] = '\x40';       // times 64/128
    const auto raw_ground = oar::read_oar(
        fixture.archive({{"archive.xml", control()}, {"terrains/a.raw", old_raw}}), for_owner());
    CHECK((*raw_ground.terrain)[255 * 256] == 20.0F && (*raw_ground.terrain)[0] == 0.0F);
}

void several_regions(Fixture& fixture) {
    const std::string several = "<archive><regions><row><region><id>" + root_id +
        "</id><dir>1_1_First</dir><size_in_meters>256,256</size_in_meters></region><region><id>" +
        foreign_owner + "</id><dir>2_1_Second</dir><size_in_meters>512,512</size_in_meters></region></row>"
        "</regions></archive>";
    const auto archive = fixture.archive({{"archive.xml", several},
        {"regions/1_1_First/objects/a.xml", later_form(part({.name = "In the first"}))},
        {"regions/2_1_Second/objects/a.xml", later_form(part({.name = "In the second"}))}});
    CHECK_REFUSED(oar::read_oar(archive, for_owner()), "1_1_First");
    auto options = for_owner();
    options.archive_region = "1_1_First";
    CHECK(oar::read_oar(archive, options).entities.at(0).name == "In the first");
    options.archive_region = foreign_owner;
    const auto second = oar::read_oar(archive, options);
    CHECK(second.entities.size() == 1 && second.entities[0].name == "In the second");
    CHECK(second.size_x == 512);
    options.archive_region = "Nowhere";
    CHECK_REFUSED(oar::read_oar(archive, options), "no region");
}

void hostile_archives(Fixture& fixture) {
    const auto refuse = [&](const std::vector<File>& files, const std::string& reason, int line) {
        const auto archive = fixture.archive(files);
        const auto why = refusal([&] { static_cast<void>(oar::read_oar(archive, for_owner())); });
        if (why.find(reason) == std::string::npos) {
            std::cerr << "line " << line << ": refused with \"" << why << '"' << std::endl;
            ++failures;
        }
    };
    const File head{"archive.xml", control()};
    refuse({head, {"objects/../../escape.xml", "x"}}, "leaves the archive", __LINE__);
    refuse({head, {"/etc/passwd", "x"}}, "not a relative path", __LINE__);
    refuse({head, {"objects\\..\\escape.xml", "x"}}, "not a relative path", __LINE__);
    refuse({head, {std::string(120, 'a') + "/../../escape", "x"}}, "leaves the archive", __LINE__);
    refuse({head, {"objects/link", "", '2'}}, "link", __LINE__);
    refuse({{"objects/a.xml", "x"}}, "no archive.xml", __LINE__);
    refuse({head, {"inventory/a.xml", "x"}}, "inventory archive", __LINE__);
    refuse({{"archive.xml", "<!DOCTYPE a [<!ENTITY b SYSTEM \"file:///c:/x\">]><archive>&b;</archive>"}},
           "document type", __LINE__);
    refuse({head, {"assets/" + texture_id + "_texture.jp2", "one"},
            {"assets/" + texture_id + "_texture.jp2", "two"}}, "two different assets", __LINE__);

    // A bomb: small on disk, over the limit unpacked.
    const auto bomb = fixture.archive({head, {"assets/" + texture_id + "_texture.jp2",
                                              std::string(8u << 20, '\0')}});
    CHECK(fs::file_size(bomb) < 100'000);
    auto options = for_owner();
    options.limits.total_bytes = 4u << 20;
    CHECK_REFUSED(oar::read_oar(bomb, options), "more than the limit");
    options = for_owner();
    options.limits.entry_bytes = 1u << 20;
    CHECK_REFUSED(oar::read_oar(bomb, options), "larger than the limit");
    options = for_owner();
    options.limits.entries = 1;
    CHECK_REFUSED(oar::read_oar(bomb, options), "more entries");

    // Cut short, and not an archive at all.
    const auto whole = fixture.archive(whole_region());
    fs::resize_file(whole, fs::file_size(whole) / 2);
    CHECK(refusal([&] { static_cast<void>(oar::read_oar(whole, for_owner())); }).starts_with("archive:"));
    const auto other = fixture.archive({});
    write_gzip(other, std::string(2048, 'x'));
    CHECK_REFUSED(oar::read_oar(other, for_owner()), "not a tar file");

    // One bad object is left out and the rest restored.
    const auto one_bad = [&](const Prim& prim, const std::string& reason, int line) {
        const auto plan = oar::read_oar(fixture.archive({head, {"objects/bad.xml", later_form(part(prim))},
            {"objects/good.xml", later_form(part({}))}}), for_owner());
        if (plan.entities.size() != 1 || plan.report.skipped.size() != 1 ||
            plan.report.skipped[0].find(reason) == std::string::npos) {
            std::cerr << "line " << line << ": " << plan.entities.size() << " prims, "
                      << (plan.report.skipped.empty() ? "" : plan.report.skipped[0]) << std::endl;
            ++failures;
        }
    };
    one_bad({.extra = "<Density>NaN</Density>"}, "not finite", __LINE__);
    one_bad({.extra = "<SoundGain>1e999</SoundGain>" + uuid("Sound", sound_id)}, "out of range", __LINE__);
    one_bad({.extra = "<TextureAnimation>***</TextureAnimation>"}, "not base64", __LINE__);
    one_bad({.flags = "Temporary"}, "temporary", __LINE__);
    std::string deep;
    for (int index = 0; index < 100; ++index) deep += "<a>";
    one_bad({.extra = deep}, "too deeply", __LINE__);
    one_bad({.extra = "&unknown;"}, "entity", __LINE__);

    // An item type the snapshot cannot store would stop the region from
    // starting; the object survives without it.
    const auto odd = oar::read_oar(fixture.archive({head, {"objects/a.xml", later_form(part({.contents =
        item("odd", root_id, texture_id, -1, -1)}))}, {"assets/" + texture_id + "_texture.jp2", "p"}}),
        for_owner());
    CHECK(odd.entities.size() == 1 && odd.entities[0].task_inventory.empty());
    CHECK(odd.report.skipped.size() == 1);

    // Inventory refuses an item with no name, so an object without one could
    // never be taken.
    const auto nameless = oar::read_oar(fixture.archive({head,
        {"objects/a.xml", later_form(part({.name = ""}))}}), for_owner());
    CHECK(nameless.entities.at(0).name == "Primitive");
}

// Halcyon's own ways of writing things.
void halcyon_forms(Fixture& fixture) {
    std::vector<std::byte> particles(86);
    const auto picture = raw(texture_id), target = raw(root_id);
    std::copy(picture.begin(), picture.end(), particles.begin() + 36);
    std::copy(target.begin(), target.end(), particles.begin() + 52);
    Prim prim;
    prim.extra = "<XmlColorType>ARGBColor:55:10:20:30</XmlColorType><Text>t</Text><ParticleSystem>" +
        base64(particles) + "</ParticleSystem><SoundOptions>1</SoundOptions>" + guid("Sound", sound_id);
    prim.shape_extra = "<PreferredPhysicsShape>ConvexHull</PreferredPhysicsShape>";
    const auto plan = oar::read_oar(fixture.archive({{"archive.xml", control()},
        {"assets/" + texture_id + "_texture.jp2", "p"},
        {"assets/" + inner_object_id + "_object.xml", std::string("\x0A\x02\x08\x01", 4)},
        {"objects/a.xml", later_form(part(prim))}}), for_owner());
    CHECK(plan.entities.size() == 1);
    const auto& entity = plan.entities.at(0);
    CHECK((entity.hover_color == std::array<std::uint8_t, 4>{10, 20, 30, 200}));
    CHECK(entity.physics_shape_type == 2);
    CHECK(entity.sound_flags == 1);
    CHECK(entity.particle_system.size() == 86);
    const auto ours = raw(planned(plan, texture_id)->id), self = raw(entity.object_id);
    CHECK(std::equal(ours.begin(), ours.end(), entity.particle_system.begin() + 36));
    CHECK(std::equal(self.begin(), self.end(), entity.particle_system.begin() + 52));
    CHECK(plan.report.skipped.size() == 1 &&
          plan.report.skipped[0].find("binary form") != std::string::npos);
}

} // namespace

int main() {
    Fixture fixture;
    fixture.root = fs::temp_directory_path() /
        ("homeworldz-oar-test-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(fixture.root);
    try {
        restores_everything(fixture);
        unknown_people_stay_unknown(fixture);
        admitted_creators_keep_their_ids(fixture);
        guards_what_is_there(fixture);
        failure_changes_nothing(fixture);
        sizes(fixture);
        several_regions(fixture);
        hostile_archives(fixture);
        halcyon_forms(fixture);
    } catch (const std::exception& error) {
        std::cerr << "unexpected: " << error.what() << std::endl;
        ++failures;
    }
    std::error_code ignored;
    fs::remove_all(fixture.root, ignored);
    if (failures == 0) std::cout << "region archive tests passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
