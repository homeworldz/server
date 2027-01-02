// What the FBX importer does with input that is not a good FBX.
//
// It cannot test what a *good* FBX becomes: the corpus that proves that is the
// Character Creator bodies, which are local-only for licence reasons and cannot
// be committed (tests/fixtures/README.md). `homeworldz-fbx-diag` is where that
// side is checked, against the real files, by a person who has them.
//
// What is testable here is the half that matters for a service: this code runs
// in the conversion worker on bytes a stranger uploaded (ADR 0035), and every
// one of these cases must come back as a refusal with a reason rather than a
// crash, a hang, or an "ok" carrying nothing.
#include "homeworldz/fbx_import.h"
#include "homeworldz/mesh_convert.h"
#include "homeworldz/slmesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::vector<std::byte> bytes(std::string_view text) {
    std::vector<std::byte> out(text.size());
    if (!text.empty()) std::memcpy(out.data(), text.data(), text.size());
    return out;
}

} // namespace

int main() {
    // Nothing at all.
    {
        const auto result = homeworldz::mesh::gltf_from_fbx({});
        if (result.ok) return 1;
        if (result.error.empty()) return 2;
        if (!result.meshes.empty()) return 3;
    }

    // Bytes that are not any file format.
    {
        const auto result = homeworldz::mesh::gltf_from_fbx(bytes("not an FBX, not anything"));
        if (result.ok) return 4;
        if (result.error.empty()) return 5;
    }

    // The binary FBX magic and then nothing — a truncated file, which is the
    // shape a cancelled upload arrives in and the one most likely to walk off
    // the end of a buffer if the reader trusts a declared length.
    {
        auto truncated = bytes("Kaydara FBX Binary  ");
        truncated.push_back(std::byte{0x00});
        truncated.push_back(std::byte{0x1a});
        truncated.push_back(std::byte{0x00});
        const auto result = homeworldz::mesh::gltf_from_fbx(truncated);
        if (result.ok) return 6;
        if (result.error.empty()) return 7;
    }

    // A GLB, offered as an FBX. Every format this server reads should refuse
    // the others by name rather than half-parse one as the other; the mesh
    // pipeline has a GLB path and this is not it.
    {
        const auto result = homeworldz::mesh::gltf_from_fbx(bytes("glTF\x02\x00\x00\x00"));
        if (result.ok) return 8;
        if (result.error.empty()) return 9;
    }

    // An ASCII FBX header with no content. ufbx parses ASCII and binary by
    // different paths, so a refusal on one is not evidence about the other.
    {
        const auto result = homeworldz::mesh::gltf_from_fbx(
            bytes("; FBX 7.4.0 project file\n\nFBXHeaderExtension:  {\n}\n"));
        if (result.ok) return 10;
        if (result.error.empty()) return 11;
    }

    // A refusal reason is shown to the creator, so it has to be a sentence
    // rather than an enum name. Every case above went through the same path;
    // this checks that path says something.
    {
        const auto result = homeworldz::mesh::gltf_from_fbx(bytes("rubbish"));
        if (result.error.size() < 8) return 12;
    }

    // The dispatch sniff. meshsmith uses this to decide which converter a
    // canonical blob wants, so a wrong answer sends a GLB down the FBX path or
    // an FBX down the type-49 one, and the failure surfaces as a converter
    // error about the wrong format entirely.
    {
        using homeworldz::mesh::looks_like_fbx;
        if (!looks_like_fbx(bytes("Kaydara FBX Binary  \x00\x1a\x00"))) return 13;
        if (!looks_like_fbx(bytes("; FBX 7.4.0 project file"))) return 14;
        // The two formats this worker converts between must not be mistaken
        // for it. A GLB begins "glTF" and a type-49 asset begins with its own
        // header; neither is an FBX.
        if (looks_like_fbx(bytes("glTF\x02\x00\x00\x00"))) return 15;
        if (looks_like_fbx({})) return 16;
        // Short inputs must not read past the end to answer.
        if (looks_like_fbx(bytes("Kay"))) return 17;
        if (looks_like_fbx(bytes(";"))) return 18;
    }

    // A square with a texture coordinate at each corner, the smallest FBX there
    // is. FBX and a viewer's mesh both count V from the bottom of the picture
    // and the glTF between them from the top, so it has to come out as it went
    // in, by way of a glTF that says the opposite.
    {
        const auto result = homeworldz::mesh::gltf_from_fbx(bytes(R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
Objects:  {
    Geometry: 100, "Geometry::Square", "Mesh" {
        Vertices: *12 {
            a: 0,0,0,100,0,0,100,100,0,0,100,0
        }
        PolygonVertexIndex: *4 {
            a: 0,1,2,-4
        }
        GeometryVersion: 124
        LayerElementUV: 0 {
            Version: 101
            Name: "UVMap"
            MappingInformationType: "ByPolygonVertex"
            ReferenceInformationType: "Direct"
            UV: *8 {
                a: 0.1,0.3,0.9,0.3,0.9,0.8,0.1,0.8
            }
        }
        Layer: 0 {
            Version: 100
            LayerElement:  {
                Type: "LayerElementUV"
                TypedIndex: 0
            }
        }
    }
    Model: 200, "Model::Square", "Mesh" {
        Version: 232
    }
}
Connections:  {
    C: "OO",200,0
    C: "OO",100,200
}
)"));
        if (!result.ok || result.meshes.size() != 1) {
            std::fprintf(stderr, "square: %s\n", result.error.c_str());
            return 19;
        }
        const auto& made = result.meshes.front().glb;
        const auto holds = [&](float value) {
            std::array<std::byte, sizeof value> wanted{};
            std::memcpy(wanted.data(), &value, sizeof value);
            return std::search(made.begin(), made.end(), wanted.begin(), wanted.end()) != made.end();
        };
        if (!holds(1.0f - 0.3f) || !holds(1.0f - 0.8f) || holds(0.3f) || holds(0.8f)) return 20;
        const auto mesh = homeworldz::slmesh::parse(homeworldz::mesh::convert_glb(made).sl_mesh);
        if (!mesh || mesh->high.empty()) return 21;
        float low = 9.0f, high = -9.0f;
        for (const auto& texcoord : mesh->high.front().texcoords) {
            low = (std::min)(low, texcoord[1]);
            high = (std::max)(high, texcoord[1]);
        }
        if (std::fabs(low - 0.3f) > 0.001f || std::fabs(high - 0.8f) > 0.001f) return 22;
    }

    return 0;
}
