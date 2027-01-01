#include "homeworldz/script/compiler.h"

#include "homeworldz/script/lexer.h"
#include "homeworldz/script/library.h"
#include "homeworldz/script/parser.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace homeworldz::script {
namespace {

const char* type_name(Type type) {
    switch (type) {
    case Type::Integer: return "integer";
    case Type::String: return "string";
    case Type::Void: return "void";
    case Type::Vector: return "vector";
    case Type::Rotation: return "rotation";
    case Type::Key: return "key";
    case Type::Float: return "float";
    case Type::List: return "list";
    }
    return "?";
}

// LSL converts between string and key implicitly wherever one is given for the
// other, and widens an integer given where a float is wanted; every other pair
// of types must match exactly. Both conversions need code (Compiler::convert).
bool assignable(Type to, Type from) {
    if (to == from) return true;
    return (to == Type::Key && from == Type::String) ||
           (to == Type::String && from == Type::Key) ||
           (to == Type::Float && from == Type::Integer);
}

// The whole compatibility surface, generated from falcon/index: every
// signature and every constant value comes from there, not from this file.
#include "lsl_index.inc"

// The functions the region answers today; Falcon's own library answers more
// (library.cpp). A script calling a function in neither does not compile,
// even though the index knows its signature: compiling
// a call that then does nothing would hide the gap from the script's author.
// That is why the sitting unit (ADR 0040) brought the handful every chair and
// pose ball calls, not only the sit functions themselves.
const std::unordered_set<std::string_view> implemented_functions = {
    "llOwnerSay",
    "llSay",
    "llSitTarget",
    "llLinkSitTarget",
    "llAvatarOnSitTarget",
    "llAvatarOnLinkSitTarget",
    "llUnSit",
    "llSetSitText",
    "llSetClickAction",
    "llSetCameraEyeOffset",
    "llSetCameraAtOffset",
    "llRequestPermissions",
    "llGetPermissions",
    "llGetPermissionsKey",
    "llStartAnimation",
    "llStopAnimation",
    "llGetInventoryName",
    "llSleep",
    "llSetTimerEvent",
    // Answered by the VM itself.
    "llGetUnixTime",
    "llGetTimestamp",
    "llGetDate",
    "llGetGMTclock",
    "llGetWallclock",
    "llGetTime",
    "llResetTime",
    "llGetAndResetTime",
    "llResetScript",
    "llGetUsedMemory",
    "llGetFreeMemory",
    "llGetMemoryLimit",
    "llWhisper",
    "llShout",
    "llRegionSay",
    "llRegionSayTo",
    "llListen",
    "llListenRemove",
    "llListenControl",
    "llDetectedKey",
    "llDetectedName",
    "llDetectedOwner",
    "llDetectedPos",
    "llDetectedRot",
    "llDetectedVel",
    "llDetectedType",
    "llDetectedLinkNumber",
    "llDetectedGroup",
    "llDetectedTouchFace",
    "llDetectedTouchUV",
    "llDetectedTouchST",
    "llDetectedTouchPos",
    "llDetectedTouchNormal",
    "llDetectedTouchBinormal",
    "llDetectedGrab",
    "llMessageLinked",
    "llGetKey",
    "llGetOwner",
    "llGetCreator",
    "llGetObjectName",
    "llGetObjectDesc",
    "llSetObjectName",
    "llSetObjectDesc",
    "llGetPos",
    "llGetRot",
    "llGetLocalPos",
    "llGetLocalRot",
    "llGetRootPosition",
    "llGetRootRotation",
    "llGetScale",
    "llGetVel",
    "llGetLinkNumber",
    "llGetNumberOfPrims",
    "llGetLinkKey",
    "llGetLinkName",
    "llGetScriptName",
    "llGetRegionName",
    "llGetRegionCorner",
    "llGetOwnerKey",
    "llKey2Name",
    "llGetInventoryNumber",
    "llGetInventoryKey",
    "llGetInventoryType",
    "llGetAttached",
    "llGetEnergy",
    "llSetText",
    "llDialog",
    "llTextBox",
    "llGetStartParameter",
    "llMinEventDelay",
    "llScriptProfiler",
    "llGetAgentSize",
    "llGetDisplayName",
    "llGetUsername",
    "llName2Key",
    "llGetRegionAgentCount",
    "llGetAgentList",
    "llGetObjectDetails",
    "llGetInventoryCreator",
    "llGetInventoryDesc",
    "llGetInventoryPermMask",
    "llGetStatus",
    "llGetObjectPrimCount",
    "llGetNotecardLine",
    "llGetNotecardLineSync",
    "llGetNumberOfNotecardLines",
    "llGetSPMaxMemory",
    "llSetMemoryLimit",
    "llGround",
    "llGroundNormal",
    "llGroundSlope",
    "llGroundContour",
    "llWater",
    "llWind",
    "llCloud",
    "llEdgeOfWorld",
    "llGetSunDirection",
    "llGetRegionSunDirection",
    "llGetMoonDirection",
    "llGetRegionMoonDirection",
    "llGetSunRotation",
    "llGetRegionSunRotation",
    "llGetMoonRotation",
    "llGetRegionMoonRotation",
    "llGetTimeOfDay",
    "llGetRegionTimeOfDay",
    "llGetDayLength",
    "llGetRegionDayLength",
    "llGetDayOffset",
    "llGetRegionDayOffset",
    "llGetRegionFPS",
    "llGetRegionTimeDilation",
    "llGetLandOwnerAt",
    "llGetParcelFlags",
    "llGetParcelMusicURL",
    "llOverMyLand",
    "llGetParcelDetails",
    "llGetAgentInfo",
    "llGetAnimation",
    "llGetAnimationList",
    "llGetAgentLanguage",
    "llGetAttachedList",
    "llRequestAgentData",
    "llRequestDisplayName",
    "llRequestUsername",
    "llRequestUserKey",
    "llGetScriptState",
    "llSetScriptState",
    "llResetOtherScript",
    "llRemoveInventory",
    "llGetInventoryAcquireTime",
    // What moves an object, and who steers it.
    "llApplyImpulse",
    "llApplyRotationalImpulse",
    "llSetVelocity",
    "llSetAngularVelocity",
    "llSetForce",
    "llSetTorque",
    "llSetForceAndTorque",
    "llGetForce",
    "llGetTorque",
    "llSetBuoyancy",
    "llSetHoverHeight",
    "llGroundRepel",
    "llStopHover",
    "llMoveToTarget",
    "llStopMoveToTarget",
    "llLookAt",
    "llRotLookAt",
    "llStopLookAt",
    "llTarget",
    "llTargetRemove",
    "llRotTarget",
    "llRotTargetRemove",
    "llSetVehicleType",
    "llSetVehicleFlags",
    "llRemoveVehicleFlags",
    "llSetVehicleFloatParam",
    "llSetVehicleVectorParam",
    "llSetVehicleRotationParam",
    "llSetPhysicsMaterial",
    "llPushObject",
    "llTakeControls",
    "llReleaseControls",
    "llSetCameraParams",
    "llClearCameraParams",
    "llGetCameraPos",
    "llGetCameraRot",
    "llGetCameraFOV",
    "llGetCameraAspect",
    "llGetMass",
    "llGetMassMKS",
    "llGetObjectMass",
    "llGetBoundingBox",
    "llGetGeometricCenter",
    "llGetCenterOfMass",
    "llGetObjectPermMask",
    "llSameGroup",
    "llGetStartString",
    "llGetNumberOfSides",
    "llGetLinkNumberOfSides",
    "llSetColor",
    "llSetLinkColor",
    "llSetAlpha",
    "llSetLinkAlpha",
    "llSetTexture",
    "llSetLinkTexture",
    "llGetColor",
    "llGetAlpha",
    "llGetTexture",
    "llScaleTexture",
    "llOffsetTexture",
    "llRotateTexture",
    "llGetTextureScale",
    "llGetTextureOffset",
    "llGetTextureRot",
    "llSetPos",
    "llSetRegionPos",
    "llSetRot",
    "llSetLocalRot",
    "llSetScale",
    "llSetPrimitiveParams",
    "llSetLinkPrimitiveParams",
    "llSetLinkPrimitiveParamsFast",
    "llGetPrimitiveParams",
    "llGetLinkPrimitiveParams",
    "llSetStatus",
    "llGetMinScaleFactor",
    "llGetMaxScaleFactor",
    "llScaleByFactor",
    "llDie",
    "llTargetOmega",
    "llGetOmega",
    "llParticleSystem",
    "llLinkParticleSystem",
    "llPlaySound",
    "llLoopSound",
    "llLoopSoundMaster",
    "llLoopSoundSlave",
    "llPlaySoundSlave",
    "llSound",
    "llLinkPlaySound",
    "llStopSound",
    "llLinkStopSound",
    "llTriggerSound",
    "llTriggerSoundLimited",
    "llPreloadSound",
    "llSoundPreload",
    "llAdjustSoundVolume",
    "llLinkAdjustSoundVolume",
    "llSetSoundRadius",
    "llLinkSetSoundRadius",
    "llSetSoundQueueing",
    "llLinkSetSoundQueueing",
    "llInstantMessage",
    "llLoadURL",
    "llMapDestination",
    "llGiveInventory",
    "llRezObject",
    "llRezAtRoot",
    "llSensor",
    "llSensorRepeat",
    "llSensorRemove",
    "llCastRay",
    "llSetTextureAnim",
    "llSetLinkTextureAnim",
    "llLinksetDataWrite",
    "llLinksetDataWriteProtected",
    "llLinksetDataRead",
    "llLinksetDataReadProtected",
    "llLinksetDataDelete",
    "llLinksetDataDeleteProtected",
    "llLinksetDataReset",
    "llLinksetDataAvailable",
    "llLinksetDataCountKeys",
    "llLinksetDataListKeys",
    "llLinksetDataFindKeys",
    "llLinksetDataCountFound",
    "llLinksetDataDeleteFound",
    "llGetEnv",
    "llGetObjectLinkKey",
    "llSetTouchText",
    "llPassTouches",
    "llGiveInventoryList",
    "llCreateLink",
    "llBreakLink",
    "llBreakAllLinks",
    "llHTTPRequest",
    "llSignRSA",
    "llVerifyRSA",
    "llVolumeDetect",
    "llCollisionFilter",
    "llPassCollisions",
    "llCollisionSound",
    "llCollisionSprite",
    "iwGetLinkInventoryName",
    "iwGetLinkInventoryType",
    "iwGetLinkInventoryKey",
    "iwGetLinkInventoryCreator",
    "iwGetLinkInventoryLastOwner",
    "iwGetLinkInventoryDesc",
    "iwGetLinkInventoryPermMask",
    "iwGetLinkInventoryNumber",
    "iwSearchInventory",
    "iwSearchLinkInventory",
    "iwSearchLinksByName",
    "iwSearchLinksByDesc",
    "iwRemoveLinkInventory",
    "iwGiveLinkInventory",
    "iwGiveLinkInventoryList",
    "iwLinkTargetOmega",
    "iwGetAngularVelocity",
    "iwAvatarOnLink",
    "iwGetObjectMassMKS",
    "iwGroundSurfaceNormal",
    "iwWind",
    "iwValidateURL",
    "iwColorConvert",
    "iwNameToColor",
    "iwFormatTime",
    "iwGetLocalTime",
    "iwGetLocalTimeOffset",
    "iwGetNotecardSegment",
    "iwGetLinkNotecardLine",
    "iwGetLinkNotecardSegment",
    "iwGetLinkNumberOfNotecardLines",
    "iwGetWorldBoundingBox",
    "iwStartLinkAnimation",
    "iwStopLinkAnimation",
    "iwRezObject",
    "iwRezAtRoot",
    "iwRezAt",
    "iwGetAgentData",
    "iwGetAgentList",
    "iwAvatarName2Key",
    "iwIsPlusUser",
    "iwDeliverInventory",
    "iwDeliverInventoryList",
    "iwHasParcelPowers",
    "llRequestURL",
    "llRequestSecureURL",
    "llReleaseURL",
    "llGetFreeURLs",
    "llGetHTTPHeader",
    "llSetContentType",
    "llHTTPResponse",
    "hwRegisterName",
    "hwDeregisterName",
    "hwGetRegistrationKey",
    "hwMessageName",
    "hwMessageObject",
    "hwMessageRemoteObject",
    "botCreateBot",
    "botRemoveBot",
    "botSitObject",
    "botStandUp",
    "osNpcCreate",
    "osNpcRemove",
    "osNpcSit",
    "osNpcStand",
};

// The events the region raises today.
const std::unordered_set<std::string_view> implemented_events = {
    "state_entry",
    "state_exit",
    "touch_start",
    "changed",
    "run_time_permissions",
    "timer",
    "attach",
    "on_rez",
    "collision_start",
    "collision",
    "collision_end",
    "land_collision_start",
    "land_collision",
    "land_collision_end",
    "http_request",
    "object_message",
};

// An index type as a Falcon type.
std::optional<Type> falcon_type(char code) {
    switch (code) {
    case 'v': return Type::Void;
    case 'i': return Type::Integer;
    case 'f': return Type::Float;
    case 's': return Type::String;
    case 'k': return Type::Key;
    case 'V': return Type::Vector;
    case 'r': return Type::Rotation;
    case 'l': return Type::List;
    default: return std::nullopt;
    }
}

std::optional<std::vector<Type>> falcon_types(std::string_view codes) {
    std::vector<Type> types;
    for (const char code : codes) {
        const auto type = falcon_type(code);
        if (!type) return std::nullopt;
        types.push_back(*type);
    }
    return types;
}

struct HostSignature {
    std::vector<Type> params;
    Type result;
};

const HostSignature* lookup_host(const std::string& name) {
    static const auto table = [] {
        std::unordered_map<std::string, HostSignature> built;
        for (const auto& function : index_functions) {
            const auto result = falcon_type(function.result);
            auto params = falcon_types(function.params);
            if (result && params) built.emplace(function.name, HostSignature{std::move(*params), *result});
        }
        return built;
    }();
    const auto it = table.find(name);
    return it == table.end() ? nullptr : &it->second;
}

const std::vector<Type>* lookup_event(const std::string& name) {
    static const auto table = [] {
        std::unordered_map<std::string, std::vector<Type>> built;
        for (const auto& event : index_events) {
            if (auto params = falcon_types(event.params)) built.emplace(event.name, std::move(*params));
        }
        return built;
    }();
    const auto it = table.find(name);
    return it == table.end() ? nullptr : &it->second;
}

// LSL's named constants, with Second Life's values. A name here that a script
// also declares as a variable is the variable's; LSL forbids that anyway.
const Value* lookup_constant(const std::string& name) {
    static const auto table = [] {
        std::unordered_map<std::string, Value> built;
        for (const auto& constant : index_integers)
            built.emplace(constant.name, Value::make_integer(constant.value));
        for (const auto& constant : index_floats)
            built.emplace(constant.name, Value::make_float(constant.value));
        for (const auto& constant : index_strings)
            built.emplace(constant.name, Value::make_string(std::string(constant.value)));
        // The one constant that is a key.
        built.at("NULL_KEY").type = Type::Key;
        for (const auto& constant : index_vectors) {
            const auto& c = constant.components;
            built.emplace(constant.name, constant.size == 4 ? Value::make_rotation(c[0], c[1], c[2], c[3])
                                                            : Value::make_vector(c[0], c[1], c[2]));
        }
        return built;
    }();
    const auto it = table.find(name);
    return it == table.end() ? nullptr : &it->second;
}

// Whether two constants are the same value, for pooling. Every field counts:
// comparing only type, integer and string made every vector literal in a
// script the first one written, since vectors carry neither.
bool same_constant(const Value& a, const Value& b) {
    return a.type == b.type && a.integer == b.integer && a.str == b.str &&
           a.components == b.components &&
           std::equal(a.items().begin(), a.items().end(), b.items().begin(), b.items().end(),
                      same_constant);
}

enum class Scope { Local, Global };

class Compiler {
public:
    Program compile(const ast::Script& script) {
        try {
            for (const auto& global : script.globals) {
                declare_global(global);
            }
            // Every function is known before any body is compiled, so one may
            // call another written after it, or itself.
            for (const auto& function : script.functions) {
                declare_function(function);
            }
            // And every state, so `state x;` may name one written later. A
            // state's name is its own kind of name: a global or a function
            // may share it.
            for (const auto& state : script.states) {
                const Here position(*this, state);
                if (states_.count(state.name) != 0) {
                    throw ScriptError("state '" + state.name + "' already defined");
                }
                states_.emplace(state.name, static_cast<std::int32_t>(program_.state_names.size()));
                program_.state_names.push_back(state.name);
            }
            compile_global_initializers();
            for (std::size_t i = 0; i < script.functions.size(); ++i) {
                compile_function(script.functions[i], i);
            }
            for (std::size_t i = 0; i < script.states.size(); ++i) {
                for (const auto& handler : script.states[i].events) {
                    compile_event(handler, static_cast<std::int32_t>(i));
                }
            }
        } catch (const ScriptError& error) {
            // A semantic error is raised without a place; it belongs to the
            // node being compiled when it was raised.
            if (error.line != 0 || line_ == 0) throw;
            throw ScriptError(error.message, line_, column_);
        }
        return std::move(program_);
    }

private:
    // The node being compiled, for placing errors. Entering a node moves here;
    // leaving it normally moves back to its parent, so a check the parent makes
    // after compiling its operands is reported at the parent. An error leaves
    // the position where it was raised.
    class Here {
    public:
        template <typename Node>
        Here(Compiler& compiler, const Node& node)
            : compiler_(compiler), line_(compiler.line_), column_(compiler.column_),
              exceptions_(std::uncaught_exceptions()) {
            if (node.line != 0) {
                compiler.line_ = node.line;
                compiler.column_ = node.column;
            }
        }
        ~Here() {
            if (std::uncaught_exceptions() != exceptions_) return;
            compiler_.line_ = line_;
            compiler_.column_ = column_;
        }
        Here(const Here&) = delete;
        Here& operator=(const Here&) = delete;

    private:
        Compiler& compiler_;
        int line_;
        int column_;
        int exceptions_;
    };

    int line_ = 0;
    int column_ = 0;

    struct Symbol {
        Scope scope;
        std::int32_t slot;
        Type type;
    };

    void declare_global(const ast::GlobalVar& global) {
        const Here position(*this, global);
        if (globals_.count(global.name) != 0) {
            throw ScriptError("global '" + global.name + "' already declared");
        }
        const std::int32_t slot = static_cast<std::int32_t>(program_.global_defaults.size());
        Value initial = default_value(global.type);
        Type folded_type = Type::Void;
        bool folded = false;
        // Once one global waits for code to run, every later one waits too,
        // so that each still gets its value in the order they are written.
        if (global.init && deferred_globals_.empty()) {
            try {
                initial = fold_constant(*global.init, folded_type);
                folded = true;
            } catch (const NotConstant&) {
                initial = default_value(global.type);
            }
        }
        if (global.init && !folded) deferred_globals_.push_back(&global);
        if (folded) {
            if (!assignable(global.type, folded_type)) {
                throw ScriptError("cannot initialize " + std::string(type_name(global.type)) +
                                  " global '" + global.name + "' with " + type_name(folded_type));
            }
            if (global.type == Type::Float && folded_type == Type::Integer) {
                initial = Value::make_float(static_cast<double>(initial.integer));
            }
            if (is_textual(global.type)) initial.type = global.type;
        }
        program_.global_defaults.push_back(std::move(initial));
        globals_.emplace(global.name, Symbol{Scope::Global, slot, global.type});
    }

    // The code that gives each global with an initializer that is not a
    // constant its value, in the order they are written. Second Life allows
    // only constants there; InWorldz ran any expression, once, before
    // state_entry, and a global read before its own turn holds its default.
    void compile_global_initializers() {
        if (deferred_globals_.empty()) return;
        scopes_.assign(1, {});
        local_count_ = 0;
        labels_.clear();
        jumps_.clear();
        in_function_ = false;
        program_.init_ip = here();
        for (const ast::GlobalVar* global : deferred_globals_) {
            const Here position(*this, *global);
            const Type value_type = compile_expression(*global->init);
            if (!convert(global->type, value_type)) {
                throw ScriptError("cannot initialize " + std::string(type_name(global->type)) + " global '" +
                                  global->name + "' with " + type_name(value_type));
            }
            emit_store(globals_.at(global->name));
        }
        emit(Op::Halt);
        program_.init_local_count = local_count_;
    }

    // Thrown by fold_constant for an initializer that needs code to run.
    struct NotConstant {};

    // A global initializer evaluated at compile time, where it can be.
    Value fold_constant(const ast::Expr& expr, Type& type) {
        if (const auto* lit = dynamic_cast<const ast::IntLiteral*>(&expr)) {
            type = Type::Integer;
            return Value::make_integer(lit->value);
        }
        if (const auto* lit = dynamic_cast<const ast::StringLiteral*>(&expr)) {
            type = Type::String;
            return Value::make_string(lit->value);
        }
        if (const auto* lit = dynamic_cast<const ast::FloatLiteral*>(&expr)) {
            type = Type::Float;
            return Value::make_float(lit->value);
        }
        if (const auto* lit = dynamic_cast<const ast::VectorLiteral*>(&expr)) {
            std::vector<double> p;
            for (const auto& component : lit->components) {
                Type component_type = Type::Void;
                const Value folded = fold_constant(*component, component_type);
                if (!is_numeric(component_type)) throw ScriptError("a vector's components must be numbers");
                p.push_back(component_type == Type::Integer ? static_cast<double>(folded.integer) : folded.number());
            }
            if (p.size() == 4) {
                type = Type::Rotation;
                return Value::make_rotation(p[0], p[1], p[2], p[3]);
            }
            type = Type::Vector;
            return Value::make_vector(p[0], p[1], p[2]);
        }
        if (const auto* lit = dynamic_cast<const ast::ListLiteral*>(&expr)) {
            std::vector<Value> items;
            for (const auto& element : lit->elements) {
                Type element_type = Type::Void;
                items.push_back(fold_constant(*element, element_type));
                if (element_type == Type::List) throw ScriptError("a list cannot hold a list");
            }
            type = Type::List;
            return Value::make_list(std::move(items));
        }
        if (const auto* ref = dynamic_cast<const ast::VarRef*>(&expr); ref != nullptr && ref->member < 0) {
            // An earlier global, by the value it starts with.
            if (const auto global = globals_.find(ref->name); global != globals_.end()) {
                type = global->second.type;
                return program_.global_defaults[static_cast<std::size_t>(global->second.slot)];
            }
            if (const Value* constant = lookup_constant(ref->name)) {
                type = constant->type;
                return *constant;
            }
        }
        if (const auto* unary = dynamic_cast<const ast::Unary*>(&expr)) {
            if (unary->op == ast::UnaryOp::Negate) {
                Value inner = fold_constant(*unary->operand, type);
                if (type == Type::Integer) {
                    inner.integer = static_cast<std::int32_t>(0u - static_cast<std::uint32_t>(inner.integer));
                    return inner;
                }
                if (type == Type::Float) return Value::make_float(-inner.number());
                if (type == Type::Vector || type == Type::Rotation) {
                    for (double& component : inner.components) component = -component;
                    if (type == Type::Vector) inner.components[3] = 0.0;
                    return inner;
                }
            }
        }
        throw NotConstant{};
    }

    static Value default_value(Type type) {
        switch (type) {
        case Type::String: return Value::make_string("");
        case Type::Key: return Value::make_key("00000000-0000-0000-0000-000000000000");
        case Type::List: return Value::make_list({});
        case Type::Vector: return Value::make_vector(0.0, 0.0, 0.0);
        case Type::Rotation: return Value::make_rotation(0.0, 0.0, 0.0, 1.0);
        case Type::Float: return Value::make_float(0.0);
        default: return Value::make_integer(0);
        }
    }

    struct FunctionSignature {
        std::int32_t index;
        std::vector<Type> params;
        Type result;
    };

    void declare_function(const ast::Function& function) {
        const Here position(*this, function);
        if (functions_.count(function.name) != 0) {
            throw ScriptError("function '" + function.name + "' already defined");
        }
        // Known to the index, whether or not anything answers it yet.
        for (const auto& known : index_functions) {
            if (function.name == known.name) {
                throw ScriptError("'" + function.name + "' is a library function and cannot be defined");
            }
        }
        FunctionSignature signature{static_cast<std::int32_t>(functions_.size()), {}, function.result};
        for (const ast::Param& param : function.params) signature.params.push_back(param.type);
        functions_.emplace(function.name, std::move(signature));
        program_.functions.push_back(FunctionEntry{function.name, 0, 0, 0});
    }

    void compile_function(const ast::Function& function, std::size_t index) {
        const Here position(*this, function);
        scopes_.assign(1, {});
        local_count_ = 0;
        labels_.clear();
        jumps_.clear();
        in_function_ = true;
        result_ = function.result;
        const std::int32_t entry_ip = here();
        for (const ast::Param& param : function.params) {
            if (scopes_.back().count(param.name) != 0) {
                throw ScriptError("parameter '" + param.name + "' named twice");
            }
            scopes_.back().emplace(param.name, Symbol{Scope::Local, local_count_++, param.type});
        }
        compile_block(*function.body);
        if (function.result == Type::Void) {
            emit(Op::Return);
        } else if (!always_returns(*function.body)) {
            throw ScriptError("function '" + function.name + "' does not return a value on every path");
        }
        resolve_jumps();
        FunctionEntry& entry = program_.functions[index];
        entry.entry_ip = entry_ip;
        entry.param_count = static_cast<std::int32_t>(function.params.size());
        entry.local_count = local_count_;
        in_function_ = false;
    }

    // Whether control cannot reach the end of a statement: it returns, or it
    // is an if whose both branches do, or a block holding such a statement.
    static bool always_returns(const ast::Stmt& stmt) {
        if (dynamic_cast<const ast::Return*>(&stmt) != nullptr) return true;
        if (dynamic_cast<const ast::StateChange*>(&stmt) != nullptr) return true;
        if (const auto* block = dynamic_cast<const ast::Block*>(&stmt)) {
            for (const auto& inner : block->statements) {
                if (always_returns(*inner)) return true;
            }
            return false;
        }
        if (const auto* branch = dynamic_cast<const ast::If*>(&stmt)) {
            return branch->else_branch && always_returns(*branch->then_branch) &&
                   always_returns(*branch->else_branch);
        }
        return false;
    }

    void compile_return(const ast::Return& ret) {
        if (!in_function_) {
            if (ret.value) throw ScriptError("an event handler cannot return a value");
            emit(Op::Return);
            return;
        }
        if (result_ == Type::Void) {
            if (ret.value) throw ScriptError("a function with no type cannot return a value");
        } else {
            if (!ret.value) throw ScriptError(std::string("this function must return ") + type_name(result_));
            const Type value_type = compile_expression(*ret.value);
            if (!convert(result_, value_type)) {
                throw ScriptError(std::string("cannot return ") + type_name(value_type) + " from a function of type " +
                                  type_name(result_));
            }
        }
        emit(Op::Return);
    }

    void compile_event(const ast::EventHandler& handler, std::int32_t state) {
        const Here position(*this, handler);
        const std::vector<Type>* signature = lookup_event(handler.name);
        if (signature == nullptr) {
            throw ScriptError("unknown event '" + handler.name + "'");
        }
        if (program_.find_event(handler.name, state) != nullptr) {
            throw ScriptError("duplicate event handler '" + handler.name + "'");
        }
        if (handler.params.size() != signature->size()) {
            throw ScriptError("event '" + handler.name + "' has the wrong parameter count");
        }

        scopes_.assign(1, {});
        local_count_ = 0;
        labels_.clear();
        jumps_.clear();
        EventEntry entry;
        entry.name = handler.name;
        entry.state = state;
        entry.entry_ip = here();
        for (std::size_t i = 0; i < handler.params.size(); ++i) {
            const ast::Param& param = handler.params[i];
            // InWorldz let a handler take as a string what the event passes
            // as a key; the value is the same text.
            const bool key_as_string = param.type == Type::String && (*signature)[i] == Type::Key;
            if (param.type != (*signature)[i] && !key_as_string) {
                throw ScriptError("parameter " + std::to_string(i + 1) + " of '" +
                                  handler.name + "' must be " + type_name((*signature)[i]));
            }
            const std::int32_t slot = local_count_++;
            scopes_.back().emplace(param.name, Symbol{Scope::Local, slot, param.type});
            entry.param_types.push_back(param.type);
        }
        compile_block(*handler.body);
        emit(Op::Halt);
        resolve_jumps();
        entry.local_count = local_count_;
        program_.events.push_back(std::move(entry));
    }

    std::int32_t emit(Op op, std::int32_t a = 0, std::int32_t b = 0) {
        program_.code.push_back(Instruction{op, a, b});
        program_.lines.push_back(line_);
        return static_cast<std::int32_t>(program_.code.size()) - 1;
    }

    // Makes the value on top of the stack, of type `from`, one of type `to`.
    // False when LSL does not convert between the two without a cast.
    bool convert(Type to, Type from) {
        if (!assignable(to, from)) return false;
        if (to == Type::Float && from == Type::Integer) emit(Op::IntToFloat);
        if (to == Type::Key && from == Type::String) emit(Op::ToKey);
        if (to == Type::String && from == Type::Key) emit(Op::ToStr);
        return true;
    }

    void patch_target(std::int32_t at, std::int32_t target) {
        program_.code[static_cast<std::size_t>(at)].a = target;
    }

    std::int32_t here() const { return static_cast<std::int32_t>(program_.code.size()); }

    std::int32_t add_constant(Value value) {
        for (std::size_t i = 0; i < program_.constants.size(); ++i) {
            if (same_constant(program_.constants[i], value)) {
                return static_cast<std::int32_t>(i);
            }
        }
        program_.constants.push_back(std::move(value));
        return static_cast<std::int32_t>(program_.constants.size()) - 1;
    }

    std::int32_t add_host(const std::string& name, Type result) {
        for (std::size_t i = 0; i < program_.host_names.size(); ++i) {
            if (program_.host_names[i] == name) {
                return static_cast<std::int32_t>(i);
            }
        }
        program_.host_names.push_back(name);
        program_.host_results.push_back(result);
        return static_cast<std::int32_t>(program_.host_names.size()) - 1;
    }

    // The local of this name that is in scope, the innermost first.
    const Symbol* find_local(const std::string& name) const {
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            if (const auto local = scope->find(name); local != scope->end()) return &local->second;
        }
        return nullptr;
    }

    Symbol resolve(const std::string& name) {
        if (const Symbol* local = find_local(name)) return *local;
        const auto global = globals_.find(name);
        if (global != globals_.end()) {
            return global->second;
        }
        throw ScriptError("undeclared variable '" + name + "'");
    }

    void emit_load(const Symbol& symbol) {
        emit(symbol.scope == Scope::Global ? Op::LoadGlobal : Op::LoadLocal, symbol.slot);
    }

    void emit_store(const Symbol& symbol) {
        emit(symbol.scope == Scope::Global ? Op::StoreGlobal : Op::StoreLocal, symbol.slot);
    }

    void compile_block(const ast::Block& block) {
        block_path_.push_back(next_block_++);
        scopes_.emplace_back();
        for (const auto& stmt : block.statements) {
            compile_statement(*stmt);
        }
        scopes_.pop_back();
        block_path_.pop_back();
    }

    void compile_statement(const ast::Stmt& stmt) {
        const Here position(*this, stmt);
        if (const auto* block = dynamic_cast<const ast::Block*>(&stmt)) {
            compile_block(*block);
        } else if (const auto* decl = dynamic_cast<const ast::VarDecl*>(&stmt)) {
            compile_var_decl(*decl);
        } else if (const auto* expr = dynamic_cast<const ast::ExprStmt*>(&stmt)) {
            compile_for_effect(*expr->expr);
        } else if (const auto* loop = dynamic_cast<const ast::While*>(&stmt)) {
            compile_while(*loop);
        } else if (const auto* count = dynamic_cast<const ast::For*>(&stmt)) {
            compile_for(*count);
        } else if (const auto* repeat = dynamic_cast<const ast::DoWhile*>(&stmt)) {
            compile_do_while(*repeat);
        } else if (const auto* branch = dynamic_cast<const ast::If*>(&stmt)) {
            compile_if(*branch);
        } else if (const auto* ret = dynamic_cast<const ast::Return*>(&stmt)) {
            compile_return(*ret);
        } else if (const auto* label = dynamic_cast<const ast::Label*>(&stmt)) {
            labels_.push_back({label->name, here(), block_path_});
        } else if (const auto* jump = dynamic_cast<const ast::Jump*>(&stmt)) {
            jumps_.push_back({jump->name, emit(Op::Jump, 0), line_, column_, block_path_});
        } else if (const auto* change = dynamic_cast<const ast::StateChange*>(&stmt)) {
            const auto found = states_.find(change->name);
            if (found == states_.end()) throw ScriptError("no state named '" + change->name + "'");
            emit(Op::State, found->second);
        } else {
            throw ScriptError("internal: unknown statement");
        }
    }

    // Points each `jump` of the function or handler just compiled at its
    // label. A name may be used for a label in more than one block: a jump
    // goes to the one in the innermost block round it, and where no block
    // round it has one, to the last one written with that name.
    void resolve_jumps() {
        for (const PendingJump& jump : jumps_) {
            const LabelDef* chosen = nullptr;
            bool chosen_encloses = false;
            for (const LabelDef& label : labels_) {
                if (label.name != jump.name) continue;
                const bool encloses = label.path.size() <= jump.path.size() &&
                                      std::equal(label.path.begin(), label.path.end(), jump.path.begin());
                if (chosen == nullptr || (encloses && (!chosen_encloses || label.path.size() >= chosen->path.size())) ||
                    (!encloses && !chosen_encloses)) {
                    chosen = &label;
                    chosen_encloses = encloses;
                }
            }
            if (chosen == nullptr) {
                throw ScriptError("no label named '" + jump.name + "'", jump.line, jump.column);
            }
            patch_target(jump.at, chosen->at);
        }
        jumps_.clear();
        labels_.clear();
    }

    void compile_var_decl(const ast::VarDecl& decl) {
        // A name may be declared again in a block inside the one that has it.
        if (scopes_.back().count(decl.name) != 0) {
            throw ScriptError("variable '" + decl.name + "' already declared");
        }
        const std::int32_t slot = local_count_++;
        if (decl.init) {
            const Type init_type = compile_expression(*decl.init);
            if (!convert(decl.type, init_type)) {
                throw ScriptError("cannot initialize " + std::string(type_name(decl.type)) +
                                  " '" + decl.name + "' with " + type_name(init_type));
            }
        } else {
            emit(Op::PushConst, default_constant(decl.type));
        }
        emit(Op::StoreLocal, slot);
        scopes_.back().emplace(decl.name, Symbol{Scope::Local, slot, decl.type});
    }

    // An expression run for what it does, its value unwanted. An assignment
    // or an increment then leaves nothing on the stack to discard.
    void compile_for_effect(const ast::Expr& expr) {
        if (const auto* assign = dynamic_cast<const ast::Assign*>(&expr)) {
            const Here position(*this, expr);
            compile_assign(*assign, false);
        } else if (const auto* step = dynamic_cast<const ast::IncDec*>(&expr)) {
            const Here position(*this, expr);
            compile_inc_dec(*step, false);
        } else if (compile_expression(expr) != Type::Void) {
            emit(Op::Pop);
        }
    }

    // `x = v`, `x += v` and the rest. The value is compiled before the
    // variable is read, which is LSL's order. With `keep`, the variable's new
    // value stays on the stack as the value of the expression.
    Type compile_assign(const ast::Assign& assign, bool keep) {
        const Symbol symbol = resolve(assign.name);
        if (assign.member >= 0) return compile_member_assign(assign, symbol, keep);
        Type value_type = compile_expression(*assign.value);
        if (assign.compound) {
            emit_load(symbol);
            value_type = emit_binary(assign.op, symbol.type, value_type);
            // The one narrowing LSL allows: integer *= float keeps the whole part.
            if (assign.op == ast::BinaryOp::Mul && symbol.type == Type::Integer && value_type == Type::Float) {
                emit(Op::CastFloatToInt);
                value_type = Type::Integer;
            }
        }
        if (!convert(symbol.type, value_type)) {
            throw ScriptError("cannot assign " + std::string(type_name(value_type)) + " to " +
                              type_name(symbol.type) + " '" + assign.name + "'");
        }
        if (keep) emit(Op::Dup);
        emit_store(symbol);
        return symbol.type;
    }

    // Which member of a vector or rotation a name's `.x` is, checked.
    static void require_member(const Symbol& symbol, const std::string& name, int member) {
        const int count = symbol.type == Type::Vector ? 3 : symbol.type == Type::Rotation ? 4 : 0;
        if (count == 0) {
            throw ScriptError("'" + name + "' is a " + type_name(symbol.type) + " and has no members");
        }
        if (member >= count) throw ScriptError("a vector has no member s");
    }

    // `v.x = e` and `v.x += e`: the member is a float, and the variable is
    // stored whole with that member replaced.
    Type compile_member_assign(const ast::Assign& assign, const Symbol& symbol, bool keep) {
        require_member(symbol, assign.name, assign.member);
        Type value_type = compile_expression(*assign.value);
        if (assign.compound) {
            emit_load(symbol);
            emit(Op::LoadMember, assign.member);
            value_type = emit_binary(assign.op, Type::Float, value_type);
        }
        if (!convert(Type::Float, value_type)) {
            throw ScriptError("cannot assign " + std::string(type_name(value_type)) + " to a member of '" +
                              assign.name + "'");
        }
        if (keep) emit(Op::Dup);
        emit_load(symbol);
        emit(Op::StoreMember, assign.member);
        emit_store(symbol);
        return Type::Float;
    }

    // ++x and x++ and their opposites, on an integer or a float.
    Type compile_inc_dec(const ast::IncDec& step, bool keep) {
        const Symbol symbol = resolve(step.name);
        if (step.member >= 0) {
            require_member(symbol, step.name, step.member);
            emit_load(symbol);
            emit(Op::LoadMember, step.member);
            if (keep && !step.prefix) emit(Op::Dup);
            emit(Op::PushConst, add_constant(Value::make_integer(1)));
            emit(step.increment ? Op::AddFloat : Op::SubFloat);
            if (keep && step.prefix) emit(Op::Dup);
            emit_load(symbol);
            emit(Op::StoreMember, step.member);
            emit_store(symbol);
            return Type::Float;
        }
        if (!is_numeric(symbol.type)) {
            throw ScriptError(std::string(step.increment ? "++" : "--") + " needs an integer or a float, and '" +
                              step.name + "' is a " + type_name(symbol.type));
        }
        const bool integer = symbol.type == Type::Integer;
        emit_load(symbol);
        if (keep && !step.prefix) emit(Op::Dup); // the old value is the expression's
        emit(Op::PushConst, add_constant(Value::make_integer(1)));
        if (step.increment) {
            emit(integer ? Op::AddInt : Op::AddFloat);
        } else {
            emit(integer ? Op::SubInt : Op::SubFloat);
        }
        if (keep && step.prefix) emit(Op::Dup);
        emit_store(symbol);
        return symbol.type;
    }

    void compile_for(const ast::For& loop) {
        for (const auto& expr : loop.init) compile_for_effect(*expr);
        const std::int32_t start = here();
        compile_condition(*loop.condition, "for condition");
        const std::int32_t exit_jump = emit(Op::JumpIfZero, 0);
        compile_block(*loop.body);
        for (const auto& expr : loop.step) compile_for_effect(*expr);
        emit(Op::Jump, start);
        patch_target(exit_jump, here());
    }

    void compile_do_while(const ast::DoWhile& loop) {
        const std::int32_t start = here();
        compile_block(*loop.body);
        compile_condition(*loop.condition, "do ... while condition");
        const std::int32_t exit_jump = emit(Op::JumpIfZero, 0);
        emit(Op::Jump, start);
        patch_target(exit_jump, here());
    }

    void compile_while(const ast::While& loop) {
        const std::int32_t start = here();
        compile_condition(*loop.condition, "while condition");
        const std::int32_t exit_jump = emit(Op::JumpIfZero, 0);
        compile_block(*loop.body);
        emit(Op::Jump, start);
        patch_target(exit_jump, here());
    }

    // A condition leaves one integer for JumpIfZero. LSL takes a string as true
    // when it is not empty, a key as true when it names something — which is
    // how a sit script asks `if (llAvatarOnSitTarget())` — and a float as true
    // when it is not zero.
    void compile_condition(const ast::Expr& expr, const char* context) {
        const Type type = compile_expression(expr);
        if (type == Type::String) {
            emit(Op::StrTruth);
        } else if (type == Type::Key) {
            emit(Op::KeyTruth);
        } else if (type == Type::Float) {
            emit(Op::PushConst, add_constant(Value::make_float(0.0)));
            emit(Op::EqualFloat);
            emit(Op::NotInt);
        } else if (type == Type::List) {
            // True when it has elements: its length less an empty list's.
            emit(Op::PushConst, add_constant(Value::make_list({})));
            emit(Op::NotEqualList);
        } else if (type == Type::Vector || type == Type::Rotation) {
            // True when it is not ZERO_VECTOR, or not ZERO_ROTATION.
            emit(Op::PushConst, default_constant(type));
            emit(Op::VecEqual);
            emit(Op::NotInt);
        } else {
            require_integer(type, context);
        }
    }

    void compile_if(const ast::If& branch) {
        compile_condition(*branch.condition, "if condition");
        const std::int32_t else_jump = emit(Op::JumpIfZero, 0);
        compile_block(*branch.then_branch);
        if (branch.else_branch) {
            const std::int32_t end_jump = emit(Op::Jump, 0);
            patch_target(else_jump, here());
            compile_block(*branch.else_branch);
            patch_target(end_jump, here());
        } else {
            patch_target(else_jump, here());
        }
    }

    // Emits code that pushes exactly one value (unless the result is Void, for a
    // void host call used as a statement) and returns the value's static type.
    Type compile_expression(const ast::Expr& expr) {
        const Here position(*this, expr);
        if (const auto* lit = dynamic_cast<const ast::IntLiteral*>(&expr)) {
            emit(Op::PushConst, add_constant(Value::make_integer(lit->value)));
            return Type::Integer;
        }
        if (const auto* lit = dynamic_cast<const ast::StringLiteral*>(&expr)) {
            emit(Op::PushConst, add_constant(Value::make_string(lit->value)));
            return Type::String;
        }
        if (const auto* lit = dynamic_cast<const ast::FloatLiteral*>(&expr)) {
            emit(Op::PushConst, add_constant(Value::make_float(lit->value)));
            return Type::Float;
        }
        if (const auto* lit = dynamic_cast<const ast::VectorLiteral*>(&expr)) {
            // Component count already checked by the parser; three is a vector
            // and four a rotation, and there is no third possibility. One
            // written all in numbers is a constant; any other is built.
            const bool rotation = lit->components.size() == 4;
            std::vector<double> parts;
            for (const auto& component : lit->components) {
                const auto number = literal_number(*component);
                if (!number) break;
                parts.push_back(*number);
            }
            if (parts.size() == lit->components.size()) {
                emit(Op::PushConst, add_constant(rotation ? Value::make_rotation(parts[0], parts[1], parts[2], parts[3])
                                                          : Value::make_vector(parts[0], parts[1], parts[2])));
                return rotation ? Type::Rotation : Type::Vector;
            }
            for (const auto& component : lit->components) {
                const Type component_type = compile_expression(*component);
                if (!is_numeric(component_type)) {
                    throw ScriptError(std::string("a ") + (rotation ? "rotation" : "vector") +
                                      "'s components must be numbers, and this is a " + type_name(component_type));
                }
            }
            emit(Op::MakeVec, static_cast<std::int32_t>(lit->components.size()));
            return rotation ? Type::Rotation : Type::Vector;
        }
        if (const auto* lit = dynamic_cast<const ast::ListLiteral*>(&expr)) {
            for (const auto& element : lit->elements) {
                const Type element_type = compile_expression(*element);
                if (element_type == Type::List || element_type == Type::Void) {
                    throw ScriptError(std::string("a list cannot hold a ") +
                                      (element_type == Type::List ? "list" : "call with no value"));
                }
            }
            emit(Op::MakeList, static_cast<std::int32_t>(lit->elements.size()));
            return Type::List;
        }
        if (const auto* ref = dynamic_cast<const ast::VarRef*>(&expr)) {
            if (find_local(ref->name) == nullptr && globals_.count(ref->name) == 0) {
                if (const Value* constant = lookup_constant(ref->name)) {
                    emit(Op::PushConst, add_constant(*constant));
                    return constant->type;
                }
            }
            const Symbol symbol = resolve(ref->name);
            emit_load(symbol);
            if (ref->member >= 0) {
                require_member(symbol, ref->name, ref->member);
                emit(Op::LoadMember, ref->member);
                return Type::Float;
            }
            return symbol.type;
        }
        if (const auto* unary = dynamic_cast<const ast::Unary*>(&expr)) {
            if (unary->op == ast::UnaryOp::Not) {
                compile_condition(*unary->operand, "operand of '!'");
                emit(Op::NotInt);
                return Type::Integer;
            }
            const Type operand = compile_expression(*unary->operand);
            if (unary->op == ast::UnaryOp::BitNot) {
                require_integer(operand, "operand of '~'");
                emit(Op::BitNot);
                return Type::Integer;
            }
            if (operand == Type::Float) {
                emit(Op::NegFloat);
                return Type::Float;
            }
            if (operand == Type::Vector || operand == Type::Rotation) {
                emit(Op::VecNeg);
                return operand;
            }
            require_integer(operand, "operand of unary '-'");
            emit(Op::NegInt);
            return Type::Integer;
        }
        if (const auto* cast = dynamic_cast<const ast::Cast*>(&expr)) {
            return compile_cast(*cast);
        }
        if (const auto* binary = dynamic_cast<const ast::Binary*>(&expr)) {
            return compile_binary(*binary);
        }
        if (const auto* call = dynamic_cast<const ast::Call*>(&expr)) {
            return compile_call(*call);
        }
        if (const auto* assign = dynamic_cast<const ast::Assign*>(&expr)) {
            return compile_assign(*assign, true);
        }
        if (const auto* step = dynamic_cast<const ast::IncDec*>(&expr)) {
            return compile_inc_dec(*step, true);
        }
        throw ScriptError("internal: unknown expression");
    }

    Type compile_cast(const ast::Cast& cast) {
        const Type operand = compile_expression(*cast.operand);
        bool known = false;
        switch (cast.target) {
        case Type::String:
            known = is_textual(operand) || operand == Type::Integer || operand == Type::Float ||
                    operand == Type::List;
            if (operand == Type::Integer) emit(Op::CastIntToStr);
            if (operand == Type::Float) emit(Op::CastFloatToStr);
            if (operand == Type::List) emit(Op::CastListToStr);
            if (operand == Type::Key) emit(Op::ToStr);
            if (operand == Type::Vector || operand == Type::Rotation) {
                known = true;
                emit(Op::CastVecToStr);
            }
            break;
        case Type::Key:
            known = is_textual(operand);
            if (operand == Type::String) emit(Op::ToKey);
            break;
        case Type::List:
            // Any single value becomes a list of one.
            known = operand != Type::Void;
            if (known && operand != Type::List) emit(Op::MakeList, 1);
            break;
        case Type::Vector:
        case Type::Rotation:
            known = operand == cast.target || operand == Type::String;
            if (operand == Type::String) emit(cast.target == Type::Vector ? Op::CastStrToVec : Op::CastStrToRot);
            break;
        case Type::Integer:
            known = operand == Type::Integer || operand == Type::Float || operand == Type::String;
            if (operand == Type::Float) emit(Op::CastFloatToInt);
            if (operand == Type::String) emit(Op::CastStrToInt);
            break;
        case Type::Float:
            known = operand == Type::Integer || operand == Type::Float || operand == Type::String;
            if (operand == Type::Integer) emit(Op::IntToFloat);
            if (operand == Type::String) emit(Op::CastStrToFloat);
            break;
        default:
            break;
        }
        if (!known) {
            throw ScriptError(std::string("cannot cast ") + type_name(operand) + " to " +
                              type_name(cast.target));
        }
        return cast.target;
    }

    // An arithmetic or ordering operator on two numbers: the integer form when
    // both are integers, the float form when either is a float.
    std::optional<Type> numeric_pair(Type lhs, Type rhs) {
        if (lhs == Type::Integer && rhs == Type::Integer) return Type::Integer;
        if (is_numeric(lhs) && is_numeric(rhs)) return Type::Float;
        return std::nullopt;
    }

    Type compile_arithmetic(Type lhs, Type rhs, Op integer_op, Op float_op, const char* op) {
        const auto type = numeric_pair(lhs, rhs);
        if (!type) throw ScriptError(std::string("operator '") + op + "' requires numbers");
        emit(*type == Type::Integer ? integer_op : float_op);
        return *type;
    }

    // An ordering. The integer forms of <= and >= are the opposite test
    // negated; a float needs its own, because nothing orders against NaN.
    // The operands are on the stack right one first (compile_binary), so each
    // test is made as its mirror image: a < b is b > a.
    Type compile_ordering(Type lhs, Type rhs, ast::BinaryOp op, const char* spelling) {
        const auto type = numeric_pair(lhs, rhs);
        if (!type) throw ScriptError(std::string("operator '") + spelling + "' requires numbers");
        const bool integer = *type == Type::Integer;
        switch (op) {
        case ast::BinaryOp::Less: op = ast::BinaryOp::Greater; break;
        case ast::BinaryOp::Greater: op = ast::BinaryOp::Less; break;
        case ast::BinaryOp::LessEqual: op = ast::BinaryOp::GreaterEqual; break;
        default: op = ast::BinaryOp::LessEqual; break;
        }
        switch (op) {
        case ast::BinaryOp::Less: emit(integer ? Op::LessInt : Op::LessFloat); break;
        case ast::BinaryOp::Greater: emit(integer ? Op::GreaterInt : Op::GreaterFloat); break;
        case ast::BinaryOp::LessEqual:
            emit(integer ? Op::GreaterInt : Op::LessEqFloat);
            if (integer) emit(Op::NotInt);
            break;
        default:
            emit(integer ? Op::LessInt : Op::GreaterEqFloat);
            if (integer) emit(Op::NotInt);
            break;
        }
        return Type::Integer;
    }

    // LSL evaluates the right operand of a binary operator first, which a
    // script can see when an operand calls a function. So the right operand
    // is under the left on the stack, and an operator for which the order
    // matters swaps them first (or, for an ordering, tests the mirror image).
    Type compile_binary(const ast::Binary& binary) {
        const Type rhs = compile_expression(*binary.rhs);
        const Type lhs = compile_expression(*binary.lhs);
        return emit_binary(binary.op, lhs, rhs);
    }

    // The operator itself, for operands already on the stack, the right one
    // under the left. A compound assignment arrives here too.
    Type emit_binary(ast::BinaryOp op, Type lhs, Type rhs) {
        if (lhs == Type::Vector || lhs == Type::Rotation || rhs == Type::Vector || rhs == Type::Rotation) {
            if (const auto result = emit_vector_binary(op, lhs, rhs)) return *result;
        }
        switch (op) {
        case ast::BinaryOp::Add:
            // A list takes anything added to either end of it.
            if ((lhs == Type::List && rhs != Type::Void) || (rhs == Type::List && lhs != Type::Void)) {
                emit(Op::Swap);
                emit(Op::ConcatList);
                return Type::List;
            }
            if (is_textual(lhs) && is_textual(rhs)) {
                emit(Op::Swap);
                emit(Op::ConcatStr);
                return Type::String;
            }
            if (!numeric_pair(lhs, rhs)) {
                throw ScriptError("operator '+' requires two numbers or two strings");
            }
            return compile_arithmetic(lhs, rhs, Op::AddInt, Op::AddFloat, "+");
        case ast::BinaryOp::Sub:
            emit(Op::Swap);
            return compile_arithmetic(lhs, rhs, Op::SubInt, Op::SubFloat, "-");
        case ast::BinaryOp::Mul:
            return compile_arithmetic(lhs, rhs, Op::MulInt, Op::MulFloat, "*");
        case ast::BinaryOp::Div:
            emit(Op::Swap);
            return compile_arithmetic(lhs, rhs, Op::DivInt, Op::DivFloat, "/");
        case ast::BinaryOp::Mod:
            require_two_integers(lhs, rhs, "%");
            emit(Op::Swap);
            emit(Op::ModInt);
            return Type::Integer;
        case ast::BinaryOp::Less: return compile_ordering(lhs, rhs, op, "<");
        case ast::BinaryOp::Greater: return compile_ordering(lhs, rhs, op, ">");
        case ast::BinaryOp::LessEqual: return compile_ordering(lhs, rhs, op, "<=");
        case ast::BinaryOp::GreaterEqual: return compile_ordering(lhs, rhs, op, ">=");
        case ast::BinaryOp::Equal:
        case ast::BinaryOp::NotEqual: {
            const bool equal = op == ast::BinaryOp::Equal;
            if (lhs == Type::List && rhs == Type::List) {
                if (!equal) emit(Op::Swap); // != is a difference, so the order matters
                emit(equal ? Op::EqualList : Op::NotEqualList);
                return Type::Integer;
            }
            if (is_textual(lhs) && is_textual(rhs)) {
                emit(equal ? Op::EqualStr : Op::NotEqualStr);
                return Type::Integer;
            }
            if (numeric_pair(lhs, rhs) == Type::Float) {
                emit(Op::EqualFloat);
                if (!equal) emit(Op::NotInt);
                return Type::Integer;
            }
            require_two_integers(lhs, rhs, equal ? "==" : "!=");
            emit(equal ? Op::EqualInt : Op::NotEqualInt);
            return Type::Integer;
        }
        case ast::BinaryOp::BitAnd:
            require_two_integers(lhs, rhs, "&");
            emit(Op::BitAnd);
            return Type::Integer;
        case ast::BinaryOp::BitOr:
            require_two_integers(lhs, rhs, "|");
            emit(Op::BitOr);
            return Type::Integer;
        case ast::BinaryOp::BitXor:
            require_two_integers(lhs, rhs, "^");
            emit(Op::BitXor);
            return Type::Integer;
        case ast::BinaryOp::ShiftLeft:
        case ast::BinaryOp::ShiftRight:
            require_two_integers(lhs, rhs, op == ast::BinaryOp::ShiftLeft ? "<<" : ">>");
            emit(Op::Swap);
            emit(op == ast::BinaryOp::ShiftLeft ? Op::ShiftLeft : Op::ShiftRight);
            return Type::Integer;
        case ast::BinaryOp::And:
            require_two_integers(lhs, rhs, "&&");
            emit(Op::LogicalAnd);
            return Type::Integer;
        case ast::BinaryOp::Or:
            require_two_integers(lhs, rhs, "||");
            emit(Op::LogicalOr);
            return Type::Integer;
        }
        throw ScriptError("internal: unknown binary operator");
    }

    // An operator with a vector or a rotation for an operand, the right one
    // under the left on the stack as ever. Nothing when LSL has no such
    // operator for the pair, and a list or a string takes what it is given.
    std::optional<Type> emit_vector_binary(ast::BinaryOp op, Type lhs, Type rhs) {
        const bool both_vectors = lhs == Type::Vector && rhs == Type::Vector;
        const bool both_rotations = lhs == Type::Rotation && rhs == Type::Rotation;
        const auto ordered = [this](Op code, Type result) {
            emit(Op::Swap);
            emit(code);
            return result;
        };
        switch (op) {
        case ast::BinaryOp::Add:
            if (both_vectors || both_rotations) return ordered(Op::VecAdd, lhs);
            if (lhs == Type::List || rhs == Type::List) return std::nullopt;
            break;
        case ast::BinaryOp::Sub:
            if (both_vectors || both_rotations) return ordered(Op::VecSub, lhs);
            break;
        case ast::BinaryOp::Mul:
            if (both_vectors) return ordered(Op::VecDot, Type::Float);
            if (both_rotations) return ordered(Op::RotMul, Type::Rotation);
            if (lhs == Type::Vector && rhs == Type::Rotation) return ordered(Op::VecRotate, Type::Vector);
            if ((lhs == Type::Vector && is_numeric(rhs)) || (is_numeric(lhs) && rhs == Type::Vector)) {
                emit(Op::VecScale);
                return Type::Vector;
            }
            break;
        case ast::BinaryOp::Div:
            if (both_rotations) return ordered(Op::RotDiv, Type::Rotation);
            if (lhs == Type::Vector && rhs == Type::Rotation) return ordered(Op::VecUnrotate, Type::Vector);
            if (lhs == Type::Vector && is_numeric(rhs)) return ordered(Op::VecDivNum, Type::Vector);
            break;
        case ast::BinaryOp::Mod:
            if (both_vectors) return ordered(Op::VecCross, Type::Vector);
            break;
        case ast::BinaryOp::Equal:
        case ast::BinaryOp::NotEqual:
            if (both_vectors || both_rotations) {
                emit(Op::VecEqual);
                if (op == ast::BinaryOp::NotEqual) emit(Op::NotInt);
                return Type::Integer;
            }
            break;
        default:
            break;
        }
        throw ScriptError(std::string("no such operator between ") + type_name(lhs) + " and " + type_name(rhs));
    }

    // A number written out, with or without a minus sign: what a vector
    // literal's component is when the literal is a constant.
    static std::optional<double> literal_number(const ast::Expr& expr) {
        if (const auto* lit = dynamic_cast<const ast::IntLiteral*>(&expr)) return static_cast<double>(lit->value);
        if (const auto* lit = dynamic_cast<const ast::FloatLiteral*>(&expr)) return lit->value;
        if (const auto* unary = dynamic_cast<const ast::Unary*>(&expr); unary && unary->op == ast::UnaryOp::Negate) {
            if (const auto inner = literal_number(*unary->operand)) return -*inner;
        }
        return std::nullopt;
    }

    Type compile_call(const ast::Call& call) {
        // print(x) evaluates x and shows it nowhere, as on Second Life's Mono.
        if (call.callee == "print" && call.args.size() == 1 && functions_.count("print") == 0) {
            if (compile_expression(*call.args[0]) != Type::Void) emit(Op::Pop);
            return Type::Void;
        }
        if (const auto found = functions_.find(call.callee); found != functions_.end()) {
            const FunctionSignature& function = found->second;
            if (call.args.size() != function.params.size()) {
                throw ScriptError("function '" + call.callee + "' expects " +
                                  std::to_string(function.params.size()) + " argument(s)");
            }
            for (std::size_t i = 0; i < call.args.size(); ++i) {
                const Type arg_type = compile_expression(*call.args[i]);
                if (!convert(function.params[i], arg_type)) {
                    throw ScriptError("argument " + std::to_string(i + 1) + " to '" + call.callee +
                                      "' must be " + type_name(function.params[i]));
                }
            }
            emit(Op::Call, function.index);
            return function.result;
        }
        const HostSignature* signature = lookup_host(call.callee);
        if (signature == nullptr) {
            throw ScriptError("unknown function '" + call.callee + "'");
        }
        if (call.args.size() != signature->params.size()) {
            throw ScriptError("function '" + call.callee + "' expects " +
                              std::to_string(signature->params.size()) + " argument(s)");
        }
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            const Type arg_type = compile_expression(*call.args[i]);
            if (!convert(signature->params[i], arg_type)) {
                throw ScriptError("argument " + std::to_string(i + 1) + " to '" + call.callee +
                                  "' must be " + type_name(signature->params[i]));
            }
        }
        const auto argc = static_cast<std::int32_t>(call.args.size());
        if (const int builtin = find_builtin(call.callee); builtin >= 0) {
            emit(Op::CallBuiltin, builtin, argc);
        } else {
            emit(Op::CallHost, add_host(call.callee, signature->result), argc);
            // A region answers a key as text; here it becomes a key.
            if (signature->result == Type::Key) emit(Op::ToKey);
        }
        return signature->result;
    }

    std::int32_t default_constant(Type type) {
        return add_constant(default_value(type));
    }

    static bool is_textual(Type type) { return type == Type::String || type == Type::Key; }
    static bool is_numeric(Type type) { return type == Type::Integer || type == Type::Float; }

    static void require_integer(Type type, const char* context) {
        if (type != Type::Integer) {
            throw ScriptError(std::string(context) + " must be an integer");
        }
    }

    static void require_two_integers(Type lhs, Type rhs, const char* op) {
        if (lhs != Type::Integer || rhs != Type::Integer) {
            throw ScriptError(std::string("operator '") + op + "' requires integers");
        }
    }

    struct PendingJump {
        std::string name;
        std::int32_t at;
        int line;
        int column;
        std::vector<int> path; // the blocks round it, the outermost first
    };
    struct LabelDef {
        std::string name;
        std::int32_t at;
        std::vector<int> path;
    };

    Program program_;
    std::unordered_map<std::string, std::int32_t> states_;
    std::vector<LabelDef> labels_;
    std::vector<PendingJump> jumps_;
    std::vector<int> block_path_;
    int next_block_ = 0;
    std::vector<const ast::GlobalVar*> deferred_globals_;
    std::unordered_map<std::string, Symbol> globals_;
    // Functions have a namespace of their own: one may share a global's name.
    std::unordered_map<std::string, FunctionSignature> functions_;
    // The locals in scope, one map for each block being compiled and the
    // outermost first. Every local still has a slot of its own.
    std::vector<std::unordered_map<std::string, Symbol>> scopes_{1};
    std::int32_t local_count_ = 0;
    bool in_function_ = false; // compiling a function's body, not an event's
    Type result_ = Type::Void; // what that function returns
};

} // namespace

Program compile(const ast::Script& script) {
    Compiler compiler;
    return compiler.compile(script);
}

bool function_is_implemented(std::string_view name) {
    return implemented_functions.contains(name) || find_builtin(name) >= 0;
}

Program compile_source(const std::string& source) {
    return compile(parse(source));
}

} // namespace homeworldz::script
