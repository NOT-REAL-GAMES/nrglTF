// SPDX-License-Identifier: Apache-2.0
#include "animation.hpp"
#include "graph.hpp"
#include "math_ops.hpp"
#include "runtime.hpp"
#include "scene.hpp"
#include "templates.hpp"

#include <cmath>
#include <cstdio>
#include <format>
#include <memory>
#include <span>
#include <string>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::printf("FAILED line %d: %s\n", line, expression);
        ++failures;
    }
}
#define CHECK(expression) check((expression), #expression, __LINE__)

/** The rejection message for an extension object, or "" when it is accepted. */
std::string rejection(const std::string& extension) {
    try {
        nrgltf::read_interactivity(extension);
        return {};
    } catch (const nrgltf::InvalidInteractivity& invalid) {
        return invalid.what();
    }
}

std::string graph(const std::string& body) { return R"({"graphs":[{)" + body + "}]}"; }

const std::string kTypes = R"("types":[{"signature":"bool"},{"signature":"int"},{"signature":"float"},{"signature":"float3"},{"signature":"ref"}])";

void test_templates() {
    using nrgltf::parse_pointer_template;
    CHECK(nrgltf::is_json_pointer(""));
    CHECK(nrgltf::is_json_pointer("/nodes/0/translation"));
    CHECK(nrgltf::is_json_pointer("/a~0b/c~1d"));
    CHECK(!nrgltf::is_json_pointer("nodes/0"));
    CHECK(!nrgltf::is_json_pointer("/a~2"));
    CHECK(!nrgltf::is_json_pointer("/a~"));

    const auto parameters = parse_pointer_template("/nodes/[index]/extensions/{target~1x}/weights");
    CHECK(parameters && parameters->size() == 2);
    CHECK(parameters && (*parameters)[0].id == "index" && (*parameters)[0].is_index);
    CHECK(parameters && (*parameters)[1].id == "target/x" && !(*parameters)[1].is_index);
    CHECK(parse_pointer_template("/literal/[[not a parameter]]")->empty());
    CHECK(!parse_pointer_template("/nodes/[a]/children/[a]"));
    CHECK(!parse_pointer_template("/nodes/[a]/children/{a}"));
    CHECK(!parse_pointer_template("/nodes/[]"));
    CHECK(!parse_pointer_template("/nodes/["));
    CHECK(!parse_pointer_template("/nodes/[a"));
    CHECK(!parse_pointer_template("/nodes/[a{b]"));
    CHECK(!parse_pointer_template("/nodes/x]y"));
    CHECK(!parse_pointer_template("nodes/[a]"));

    const auto ids = nrgltf::parse_message_template("x = {x}, braces {{kept}}, y = {y}");
    CHECK(ids && ids->size() == 2 && (*ids)[0] == "x" && (*ids)[1] == "y");
    CHECK(nrgltf::parse_message_template("plain")->empty());
    CHECK(!nrgltf::parse_message_template("open {x"));
    CHECK(!nrgltf::parse_message_template("stray } brace"));
}

void test_operations() {
    const nrgltf::Operation* add = nrgltf::find_operation("math/add");
    CHECK(add != nullptr && add->inputs().size() == 2 && add->outputs().size() == 1);
    CHECK(add != nullptr && add->inputs()[0].grouped && (add->inputs()[0].types & nrgltf::type_bit(nrgltf::TypeKind::Float3)) != 0);
    CHECK(add != nullptr && (add->inputs()[0].types & nrgltf::type_bit(nrgltf::TypeKind::Bool)) == 0);
    CHECK(nrgltf::find_operation("math/Add") == nullptr);
    CHECK(nrgltf::find_operation("") == nullptr);
    const nrgltf::Operation* select = nrgltf::find_operation("event/onSelect");
    CHECK(select != nullptr && select->extension == "KHR_node_selectability");
    for (std::size_t i = 1; i < nrgltf::operations().size(); ++i) {
        CHECK(nrgltf::operations()[i - 1].name < nrgltf::operations()[i].name);
    }
}

void test_extension_object() {
    CHECK(rejection(R"({"graphs":[{}]})").empty());
    CHECK(!rejection(R"({})").empty());
    CHECK(!rejection(R"({"graphs":[]})").empty());
    CHECK(!rejection(R"({"graphs":{}})").empty());
    CHECK(!rejection(R"({"graphs":[{}],"graph":1})").empty());
    CHECK(!rejection(R"({"graphs":[{}],"graph":0.5})").empty());
    CHECK(!rejection(R"({"graphs":[{}],"graph":"0"})").empty());
    CHECK(rejection(R"({"graphs":[{}],"graph":0.0})").empty());
    // only the default graph has to be valid
    CHECK(rejection(R"({"graphs":[{"types":[]},{}],"graph":1})").empty());
    CHECK(!rejection(R"({"graphs":[{},{"types":[]}],"graph":1})").empty());
}

void test_literals() {
    CHECK(rejection(graph(kTypes + R"(,"variables":[{"type":3,"value":[1,2.5,"NaN"]},{"type":4,"value":[null]},{"type":4,"value":["/nodes/0"]},{"type":1}])")).empty());
    CHECK(!rejection(graph(kTypes + R"(,"variables":[{"type":3,"value":[1,2]}])")).empty());
    CHECK(!rejection(graph(kTypes + R"(,"variables":[{"type":1,"value":[1.5]}])")).empty());
    CHECK(!rejection(graph(kTypes + R"(,"variables":[{"type":1,"value":[2147483648]}])")).empty());
    CHECK(!rejection(graph(kTypes + R"(,"variables":[{"type":0,"value":[1]}])")).empty());
    CHECK(!rejection(graph(kTypes + R"(,"variables":[{"type":2,"value":["1"]}])")).empty());
    CHECK(!rejection(graph(kTypes + R"(,"variables":[{"type":4,"value":["nodes/0"]}])")).empty());
    CHECK(!rejection(graph(kTypes + R"(,"variables":[{"type":9}])")).empty());
    CHECK(!rejection(graph(R"("variables":[{"type":0}])")).empty());
    CHECK(!rejection(graph(R"("types":[{"signature":"int"},{"signature":"int"}])")).empty());
    CHECK(rejection(graph(R"("types":[{"signature":"custom"},{"signature":"custom"}])")).empty());

    const nrgltf::Graph read = nrgltf::read_interactivity(graph(kTypes + R"(,"variables":[{"name":"speed","type":3,"value":[1,2.5,-3]}])"));
    CHECK(read.variables.size() == 1 && read.variables[0].name == "speed");
    CHECK(read.variables[0].initial.has_value && read.variables[0].initial.numbers == std::vector<double>({1, 2.5, -3}));
    CHECK(read.types.size() == 5 && read.types[3] == nrgltf::TypeKind::Float3);
}

void test_nodes() {
    const std::string declarations = R"(,"declarations":[{"op":"event/onStart"},{"op":"math/add"},{"op":"flow/branch"},{"op":"math/eq"},{"op":"variable/get"},{"op":"pointer/set"}])";
    // onStart -> branch(condition = (1 + 2 == 3))
    const std::string valid = graph(kTypes + declarations + R"(,"nodes":[
        {"declaration":1,"values":{"a":{"type":1,"value":[1]},"b":{"type":1,"value":[2]}}},
        {"declaration":3,"values":{"a":{"node":0},"b":{"type":1,"value":[3]}}},
        {"declaration":0,"flows":{"out":{"node":3}}},
        {"declaration":2,"values":{"condition":{"node":1,"socket":"value"}}}])");
    CHECK(rejection(valid).empty());
    const nrgltf::Graph read = nrgltf::read_interactivity(valid);
    CHECK(read.nodes.size() == 4);
    CHECK(read.nodes[0].outputs.size() == 1 && read.nodes[0].outputs[0].kind == nrgltf::TypeKind::Int);
    CHECK(read.nodes[1].outputs[0].kind == nrgltf::TypeKind::Bool);
    CHECK(read.nodes[2].flows.size() == 1 && read.nodes[2].flows[0].node == 3 && read.nodes[2].flows[0].socket == "in");
    CHECK(std::holds_alternative<nrgltf::Link>(read.nodes[3].inputs[0].source));

    const auto with_nodes = [&](const std::string& nodes) { return rejection(graph(kTypes + declarations + R"(,"nodes":[)" + nodes + "]")); };
    // mixed types in one type group
    CHECK(!with_nodes(R"({"declaration":1,"values":{"a":{"type":1,"value":[1]},"b":{"type":2,"value":[2]}}})").empty());
    // a type the operation does not accept
    CHECK(!with_nodes(R"({"declaration":1,"values":{"a":{"type":0,"value":[true]},"b":{"type":0,"value":[true]}}})").empty());
    // a missing input
    CHECK(!with_nodes(R"({"declaration":1,"values":{"a":{"type":1,"value":[1]}}})").empty());
    // a value wired to a later node, and a flow leading backwards
    CHECK(!with_nodes(R"({"declaration":2,"values":{"condition":{"node":1}}},{"declaration":3,"values":{"a":{"type":1},"b":{"type":1}}})").empty());
    CHECK(!with_nodes(R"({"declaration":0},{"declaration":0,"flows":{"out":{"node":0}}})").empty());
    CHECK(!with_nodes(R"({"declaration":0,"flows":{"out":{"node":5}}})").empty());
    // a declaration that does not exist
    CHECK(!with_nodes(R"({"declaration":9})").empty());
    // variable/get needs a variable, and the graph has none
    CHECK(!with_nodes(R"({"declaration":4,"configuration":{"variable":{"value":[0]}}})").empty());
    // pointer/set: the template's parameter needs an int input
    const std::string pointer_set = R"({"declaration":5,"configuration":{"pointer":{"value":["/nodes/[n]/translation"]},"type":{"value":[3]}},"values":{"value":{"type":3},"n":{"type":)";
    CHECK(with_nodes(pointer_set + "1}}}").empty());
    CHECK(!with_nodes(pointer_set + "2}}}").empty());

    CHECK(!rejection(graph(R"("declarations":[{"op":"math/nope"}])")).empty());
    CHECK(!rejection(graph(R"("declarations":[{"op":"math/add"},{"op":"math/add"}])")).empty());
    CHECK(!rejection(graph(R"("declarations":[{"op":"math/add","inputValueSockets":{"a":{"type":0}}}])")).empty());
    CHECK(!rejection(graph(R"("nodes":[{"declaration":0}])")).empty());
}

void test_extension_operations() {
    // an operation of an unknown extension is valid; its sockets come from the declaration
    const std::string declarations = R"(,"declarations":[{"op":"ui/showLine","extension":"NRG_interactivity_ui","inputValueSockets":{"text":{"type":1},"speaker":{"type":1},"duration":{"type":2}}},)"
        R"({"op":"input/get","extension":"NRG_interactivity_input","outputValueSockets":{"pressed":{"type":0}}},{"op":"flow/branch"}])";
    const std::string line = R"({"declaration":0,"values":{"text":{"type":1,"value":[0]},"speaker":{"type":1,"value":[-1]},"duration":{"type":2,"value":["NaN"]}}})";
    CHECK(rejection(graph(kTypes + declarations + R"(,"nodes":[)" + line + R"(,{"declaration":1},{"declaration":2,"values":{"condition":{"node":1,"socket":"pressed"}}}])")).empty());
    // a declared input left out, and an output that was not declared
    CHECK(!rejection(graph(kTypes + declarations + R"(,"nodes":[{"declaration":0,"values":{"text":{"type":1}}}])")).empty());
    CHECK(!rejection(graph(kTypes + declarations + R"(,"nodes":[{"declaration":1},{"declaration":2,"values":{"condition":{"node":0,"socket":"value"}}}])")).empty());
}

void test_container() {
    CHECK(nrgltf::gltf_json_of("{}") == "{}");
    CHECK(nrgltf::gltf_json_of("\xEF\xBB\xBF{}") == "{}");
    std::string glb("glTF\x02\x00\x00\x00\x16\x00\x00\x00\x02\x00\x00\x00JSON{}", 22);
    CHECK(nrgltf::gltf_json_of(glb) == "{}");
    bool threw = false;
    try { nrgltf::gltf_json_of(std::string_view(glb).substr(0, 21)); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    CHECK(!nrgltf::find_interactivity_extension(R"({"asset":{"version":"2.0"}})"));
    CHECK(nrgltf::find_interactivity_extension(R"({"extensions":{"KHR_interactivity":{"graphs":[{}]}}})") == R"({"graphs":[{}]})");
}

}  // namespace

nrgltf::Value pure(const char* op, std::initializer_list<nrgltf::Value> inputs) {
    const std::vector<nrgltf::Value> in(inputs);
    nrgltf::Value out[4];
    nrgltf::find_pure_function(op)(in, std::span<nrgltf::Value>(out));
    return out[0];
}

void test_math() {
    using nrgltf::Value;
    CHECK(nrgltf::find_pure_function("math/nope") == nullptr);
    // int arithmetic wraps to 32 bits; division by zero gives 0
    CHECK(pure("math/add", {Value::of_int(2147483647), Value::of_int(1)}).as_int() == -2147483647 - 1);
    CHECK(pure("math/mul", {Value::of_int(65536), Value::of_int(65536)}).as_int() == 0);
    CHECK(pure("math/div", {Value::of_int(7), Value::of_int(0)}).as_int() == 0);
    CHECK(pure("math/div", {Value::of_int(-7), Value::of_int(2)}).as_int() == -3);
    CHECK(pure("math/add", {Value::of_float(0.5), Value::of_float(0.25)}).as_float() == 0.75);
    CHECK(std::isinf(pure("math/div", {Value::of_float(1), Value::of_float(0)}).as_float()));
    // rounding is half away from zero
    CHECK(pure("math/round", {Value::of_float(-2.5)}).as_float() == -3);
    CHECK(pure("math/round", {Value::of_float(2.5)}).as_float() == 3);
    CHECK(pure("math/lt", {Value::of_float(1), Value::of_float(2)}).as_bool());
    CHECK(!pure("math/eq", {Value::of_float(std::nan("")), Value::of_float(std::nan(""))}).as_bool());
    CHECK(pure("type/floatToInt", {Value::of_float(-2.9)}).as_int() == -2);
    CHECK(pure("ref/eq", {Value::of_ref(std::nullopt), Value::of_ref(std::nullopt)}).as_bool());
    CHECK(!pure("ref/eq", {Value::of_ref("/nodes/0"), Value::of_ref("/meshes/0")}).as_bool());
    CHECK(std::isnan(Value::default_of(nrgltf::TypeKind::Float3).n[2]));
    CHECK(Value::default_of(nrgltf::TypeKind::Int).as_int() == 0);
}

void test_scene() {
    nrgltf::Scene scene(nrgltf::read_scene(
        R"({"nodes":[{"children":[1],"translation":[1,0,0],"scale":[2,2,2]},{"mesh":3,"translation":[0,1,0]},)"
        R"({"matrix":[1,0,0,0, 0,1,0,0, 0,0,1,0, 4,5,6,1]}]})"));
    CHECK(scene.nodes().size() == 3);
    CHECK(scene.get("/nodes.length")->as_int() == 3);
    CHECK(scene.get("/nodes/1/translation")->n[1] == 1);
    CHECK(scene.get("/nodes/2/translation")->n[2] == 6);
    CHECK(*scene.get("/nodes/1/mesh")->pointer == "/meshes/3");
    CHECK(!scene.get("/nodes/0/mesh"));
    CHECK(*scene.get("/nodes/0/children/0")->pointer == "/nodes/1");
    CHECK(scene.get("/nodes/0/children.length")->as_int() == 1);
    CHECK(!scene.get("/nodes/0/children/1") && !scene.get("/nodes/3/translation") && !scene.get("/nodes/01/translation"));
    // a child's global matrix carries its parent's translation and scale
    const auto global = scene.get("/nodes/1/globalMatrix");
    CHECK(global && global->kind == nrgltf::TypeKind::Float4x4 && global->n[12] == 1 && global->n[13] == 2 && global->n[0] == 2);

    nrgltf::Value moved = nrgltf::Value::default_of(nrgltf::TypeKind::Float3);
    moved.n = {7, 8, 9};
    CHECK(scene.set("/nodes/1/translation", moved) && scene.get("/nodes/1/translation")->n[0] == 7);
    // wrong type, read-only and unknown properties are refused
    CHECK(!scene.set("/nodes/1/rotation", moved) && !scene.set("/nodes/1/globalMatrix", moved) && !scene.set("/nodes/9/scale", moved));
    CHECK(!scene.set("/materials/0/emissiveFactor", moved));
}

/** Ticks a graph for the given number of 0.1 second steps and returns the log lines it wrote. */
std::vector<std::string> run(const std::string& extension, int ticks, nrgltf::ObjectModel* objects = nullptr) {
    const nrgltf::Graph graph = nrgltf::read_interactivity(extension);
    nrgltf::Runtime runtime(graph, objects);
    std::vector<std::string> log;
    runtime.on_log = [&](int, std::string_view message) { log.emplace_back(message); };
    for (int i = 0; i < ticks; ++i) { runtime.tick(0.1); }
    return log;
}

void test_runtime() {
    const std::string declarations = R"(,"declarations":[{"op":"event/onStart"},{"op":"debug/log"},{"op":"flow/for"},{"op":"flow/setDelay"},)"
        R"({"op":"flow/sequence"},{"op":"pointer/set"},{"op":"pointer/get"},{"op":"math/quatFromAngles"}],)";
    // a loop logs its index for each pass, then once more when it has completed
    auto log = run(graph(kTypes + declarations + R"("nodes":[
        {"declaration":0,"flows":{"out":{"node":1}}},
        {"declaration":2,"values":{"startIndex":{"type":1,"value":[0]},"endIndex":{"type":1,"value":[3]}},
         "flows":{"loopBody":{"node":2},"completed":{"node":2}}},
        {"declaration":1,"configuration":{"message":{"value":["i={i}"]}},"values":{"i":{"node":1,"socket":"index"}}}])"), 1);
    CHECK(log == std::vector<std::string>({"i=0", "i=1", "i=2", "i=3"}));

    // a sequence runs its flows in the order of their names; a delay continues in a later tick
    const std::string delayed = graph(kTypes + declarations + R"("nodes":[
        {"declaration":0,"flows":{"out":{"node":1}}},
        {"declaration":4,"flows":{"b":{"node":3},"a":{"node":2}}},
        {"declaration":3,"values":{"duration":{"type":2,"value":[0.25]}},"flows":{"done":{"node":4}}},
        {"declaration":1,"configuration":{"message":{"value":["now"]}}},
        {"declaration":1,"configuration":{"message":{"value":["later"]}}}])");
    CHECK(run(delayed, 3) == std::vector<std::string>({"now"}));
    CHECK(run(delayed, 5) == std::vector<std::string>({"now", "later"}));

    // pointer/set takes `err` when nothing resolves the pointer and `out` when the scene does
    const std::string pointers = graph(kTypes + declarations + R"("nodes":[
        {"declaration":0,"flows":{"out":{"node":1}}},
        {"declaration":5,"configuration":{"pointer":{"value":["/nodes/{node}/translation"]},"type":{"value":[3]}},
         "values":{"node":{"type":4,"value":["/nodes/0"]},"value":{"type":3,"value":[1,2,3]}},"flows":{"out":{"node":3},"err":{"node":4}}},
        {"declaration":6,"configuration":{"pointer":{"value":["/nodes/0/translation"]},"type":{"value":[3]}}},
        {"declaration":1,"configuration":{"message":{"value":["set {v} {ok}"]}},"values":{"v":{"node":2,"socket":"value"},"ok":{"node":2,"socket":"isValid"}}},
        {"declaration":1,"configuration":{"message":{"value":["err"]}}}])");
    CHECK(run(pointers, 1) == std::vector<std::string>({"err"}));
    nrgltf::Scene scene(nrgltf::read_scene(R"({"nodes":[{}]})"));
    CHECK(run(pointers, 1, &scene) == std::vector<std::string>({"set [1, 2, 3] true"}));

    // an unknown rotation order falls back to yxz; a quarter turn about x alone is the same in any order
    log = run(graph(R"("types":[{"signature":"float"},{"signature":"float4"}],"declarations":[{"op":"event/onStart"},{"op":"debug/log"},{"op":"math/quatFromAngles"},{"op":"math/extract4"}],"nodes":[
        {"declaration":2,"configuration":{"order":{"value":["XYZ"]}},"values":{"x":{"type":0,"value":[3.141592653589793]},"y":{"type":0,"value":[0]},"z":{"type":0,"value":[0]}}},
        {"declaration":3,"values":{"a":{"node":0,"socket":"value"}}},
        {"declaration":0,"flows":{"out":{"node":3}}},
        {"declaration":1,"configuration":{"message":{"value":["x={x}"]}},"values":{"x":{"node":1,"socket":"0"}}}])"), 1);
    CHECK(log == std::vector<std::string>({"x=1"}));
}

/** One animation that moves node 0 from x = 0 to x = 2 over one second, with its data in a data URI. */
const std::string kAnimated = R"({"nodes":[{}],"buffers":[{"byteLength":32,"uri":"data:application/octet-stream;base64,AAAAAAAAgD8AAAAAAAAAAAAAAAAAAABAAAAAAAAAAAA="}],
    "bufferViews":[{"buffer":0,"byteLength":8},{"buffer":0,"byteOffset":8,"byteLength":24}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"SCALAR"},{"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"}],
    "animations":[{"channels":[{"sampler":0,"target":{"node":0,"path":"translation"}},{"sampler":0,"target":{"node":0,"path":"weights"}}],
                   "samplers":[{"input":0,"output":1}]},
                  {"channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}],"samplers":[{"input":0,"output":9}]}]})";

void test_animation_data() {
    const auto animations = nrgltf::read_animations(kAnimated, {});
    CHECK(animations.size() == 2);
    // the weights channel is left out, and so is the channel whose accessor does not exist
    CHECK(animations[0].channels.size() == 1 && animations[1].channels.empty());
    CHECK(animations[0].min_time == 0 && animations[0].max_time == 1 && std::isnan(animations[1].max_time));
    double value[3] = {};
    animations[0].channels[0].sample(0.25, value);
    CHECK(value[0] == 0.5 && value[1] == 0);
    animations[0].channels[0].sample(-1, value);
    CHECK(value[0] == 0);
    animations[0].channels[0].sample(7, value);
    CHECK(value[0] == 2);

    // an accessor that reaches past its buffer is refused, not read
    std::string truncated = kAnimated;
    truncated.replace(truncated.find(R"("count":2,"type":"VEC3")"), 9, R"("count":3)");
    CHECK(nrgltf::read_animations(truncated, {})[0].channels.empty());

    // a buffer without a URI is the BIN chunk of a .glb
    const std::string glb = std::string("glTF\x02\0\0\0\x24\0\0\0\x04\0\0\0JSON{}  \x08\0\0\0", 28) + std::string("BIN\0", 4) + "12345678";
    CHECK(nrgltf::glb_binary_of(glb) == "12345678");
    CHECK(nrgltf::glb_binary_of("{}").empty() && nrgltf::glb_binary_of(glb.substr(0, 30)).empty());
}

void test_animation_playback() {
    const auto animations = nrgltf::read_animations(kAnimated, {});
    nrgltf::Scene scene(nrgltf::read_scene(kAnimated));
    // on start: play animation 0 from 0 to 1 at double speed; log when it is done
    const nrgltf::Graph graph_model = nrgltf::read_interactivity(graph(kTypes + R"(,"declarations":[{"op":"event/onStart"},{"op":"animation/start"},{"op":"debug/log"},{"op":"pointer/get"}],"nodes":[
        {"declaration":0,"flows":{"out":{"node":2}}},
        {"declaration":3,"configuration":{"pointer":{"value":["/animations/0/extensions/KHR_interactivity/isPlaying"]},"type":{"value":[0]}}},
        {"declaration":1,"values":{"animation":{"type":4,"value":["/animations/0"]},"startTime":{"type":2,"value":[0]},"endTime":{"type":2,"value":[1]},
         "speed":{"type":2,"value":[2]}},"flows":{"done":{"node":3},"err":{"node":3}}},
        {"declaration":2,"configuration":{"message":{"value":["done {p}"]}},"values":{"p":{"node":1,"socket":"value"}}}])"));
    nrgltf::Runtime runtime(graph_model, &scene, animations);
    std::vector<std::string> log;
    runtime.on_log = [&](int, std::string_view message) { log.emplace_back(message); };
    runtime.tick(0);
    CHECK(scene.get("/nodes/0/translation")->n[0] == 0);
    runtime.tick(0.25);
    CHECK(scene.get("/nodes/0/translation")->n[0] == 1 && log.empty());
    runtime.tick(0.5);
    // it rests on its end pose, and `done` sees it stopped
    CHECK(scene.get("/nodes/0/translation")->n[0] == 2);
    CHECK(log == std::vector<std::string>({"done false"}));
}

void test_scene_properties() {
    nrgltf::Scene scene(nrgltf::read_scene(R"({"asset":{"version":"2.1"},"extensionsUsed":["KHR_lights_punctual","EXT_unknown"],"scene":0,
        "scenes":[{"nodes":[0]}],
        "nodes":[{"children":[1]},{"camera":0,"mesh":0,"translation":[0,0,3],"extensions":{"KHR_lights_punctual":{"light":0},"KHR_node_visibility":{}}}],
        "meshes":[{"primitives":[{"material":0,"targets":[{},{}]}],"weights":[0.25,0.5]}],
        "materials":[{"pbrMetallicRoughness":{"metallicFactor":0.5,"baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"scale":[2,2]}}}},
                      "doubleSided":true,"extensions":{"KHR_materials_ior":{}}}],
        "cameras":[{"type":"perspective","perspective":{"yfov":1,"znear":0.5}}],
        "extensions":{"KHR_lights_punctual":{"lights":[{"type":"spot","intensity":4}]}}})"));
    using nrgltf::Value;
    const std::string material = "/materials/0/";
    // given values, schema defaults, and properties that only exist with their extension or parent
    CHECK(scene.get(material + "pbrMetallicRoughness/metallicFactor")->as_float() == 0.5);
    CHECK(scene.get(material + "pbrMetallicRoughness/roughnessFactor")->as_float() == 1);
    CHECK(scene.get(material + "pbrMetallicRoughness/baseColorFactor")->n[3] == 1);
    CHECK(scene.get(material + "extensions/KHR_materials_ior/ior")->as_float() == 1.5);
    CHECK(!scene.get(material + "extensions/KHR_materials_sheen/sheenRoughnessFactor") && !scene.get(material + "normalTexture/scale"));
    CHECK(scene.get(material + "pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/scale")->n[0] == 2);
    CHECK(scene.get(material + "pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/rotation")->as_float() == 0);
    CHECK(scene.set(material + "pbrMetallicRoughness/metallicFactor", Value::of_float(2)));
    CHECK(scene.get(material + "pbrMetallicRoughness/metallicFactor")->as_float() == 2);
    // read-only, wrong type and unknown properties are refused
    CHECK(scene.get(material + "doubleSided")->as_bool() && !scene.set(material + "doubleSided", Value::of_bool(false)));
    CHECK(!scene.set(material + "pbrMetallicRoughness/metallicFactor", Value::of_int(1)) && !scene.set("/materials/1/alphaCutoff", Value::of_float(1)));

    const std::string light = "/extensions/KHR_lights_punctual/lights/0/";
    CHECK(scene.get(light + "intensity")->as_float() == 4 && scene.get(light + "color")->n[1] == 1);
    CHECK(std::isinf(scene.get(light + "range")->as_float()) && scene.get(light + "spot/innerConeAngle")->as_float() == 0);
    CHECK(*scene.get("/nodes/1/extensions/KHR_lights_punctual/light")->pointer == "/extensions/KHR_lights_punctual/lights/0");
    CHECK(scene.get("/nodes/1/extensions/KHR_node_visibility/visible")->as_bool() && !scene.get("/nodes/0/extensions/KHR_node_visibility/visible"));
    CHECK(scene.set("/nodes/1/extensions/KHR_node_visibility/visible", Value::of_bool(false)));

    CHECK(scene.get("/nodes/1/weights.length")->as_int() == 2 && scene.get("/nodes/1/weights/1")->as_float() == 0.5);
    CHECK(!scene.get("/nodes/0/weights.length") && !scene.get("/nodes/1/weights/2"));
    CHECK(scene.set("/nodes/1/weights/0", Value::of_float(1)) && scene.get("/nodes/1/weights/0")->as_float() == 1);
    CHECK(*scene.get("/nodes/1/parent")->pointer == "/nodes/0" && !scene.get("/nodes/0/parent"));
    CHECK(*scene.get("/scene")->pointer == "/scenes/0" && *scene.get("/scenes/0/nodes/0")->pointer == "/nodes/0");
    CHECK(*scene.get("/meshes/0/primitives/0/material")->pointer == "/materials/0" && scene.get("/meshes.length")->as_int() == 1);
    CHECK(scene.get("/cameras/0/perspective/yfov")->as_float() == 1 && !scene.get("/cameras/0/perspective/zfar"));

    const std::string capabilities = "/extensions/KHR_interactivity/";
    CHECK(scene.get(capabilities + "asset/majorVersion")->as_int() == 2 && scene.get(capabilities + "asset/minorVersion")->as_int() == 1);
    CHECK(scene.get(capabilities + "asset/extensions/KHR_lights_punctual/enabled")->as_bool());
    CHECK(!scene.get(capabilities + "asset/extensions/EXT_unknown/enabled") && !scene.get(capabilities + "asset/extensions/KHR_materials_ior/enabled"));
    CHECK(scene.get(capabilities + "limits/maxActiveDelays")->as_int() == 2147483647);

    // the active camera always resolves, reads NaN until the host names one, and cannot be written
    CHECK(std::isnan(scene.get(capabilities + "activeCamera/position")->n[0]));
    CHECK(scene.data().camera_node == 1u);
    const auto camera = scene.camera_of_node(1, 2.0);
    CHECK(camera && !camera->orthographic && camera->position[2] == 3 && camera->first == 2.0 && camera->second == 1 && std::isinf(camera->zfar));
    scene.set_active_camera(camera);
    CHECK(scene.get(capabilities + "activeCamera/position")->n[2] == 3 && scene.get(capabilities + "activeCamera/perspective/znear")->as_float() == 0.5);
    CHECK(std::isnan(scene.get(capabilities + "activeCamera/orthographic/xmag")->as_float()));
    CHECK(!scene.set(capabilities + "activeCamera/position", *scene.get("/nodes/1/translation")));

    // a file with nothing in it still answers the lengths
    nrgltf::Scene empty(nrgltf::read_scene("{}"));
    CHECK(empty.get("/materials.length")->as_int() == 0 && !empty.get("/scene") && !empty.data().camera_node);
}

void test_input() {
    nrgltf::Scene scene(nrgltf::read_scene(R"({"extensions":{"NRG_interactivity_input":{"actions":[{"name":"Go","kind":"button"},{"name":"Off","kind":"button","enabled":false}]}}})"));
    CHECK(scene.get("/extensions/NRG_interactivity_input/actions.length")->as_int() == 2);
    const std::string sockets = R"("extension":"NRG_interactivity_input","outputValueSockets":)";
    // releasing action 0 logs how long it was held and what input/get reads; action 1 is disabled; action 9 does not exist
    const nrgltf::Graph model = nrgltf::read_interactivity(graph(R"("types":[{"signature":"bool"},{"signature":"int"},{"signature":"float"},{"signature":"float2"},{"signature":"ref"}],
        "declarations":[{"op":"event/onInputReleased",)" + sockets + R"({"controllerIndex":{"type":1},"duration":{"type":2},"event":{"type":4}}},
                        {"op":"input/get",)" + sockets + R"({"pressed":{"type":0},"value":{"type":3}}},{"op":"debug/log"},
                        {"op":"event/onInputPressed",)" + sockets + R"({"controllerIndex":{"type":1},"event":{"type":4}}}],
        "nodes":[{"declaration":1,"configuration":{"action":{"value":[0]}}},
                 {"declaration":0,"configuration":{"action":{"value":[0]}},"flows":{"out":{"node":2}}},
                 {"declaration":2,"configuration":{"message":{"value":["held {d} by {c}, now {p} {v}"]}},
                  "values":{"d":{"node":1,"socket":"duration"},"c":{"node":1,"socket":"controllerIndex"},"p":{"node":0,"socket":"pressed"},"v":{"node":0,"socket":"value"}}},
                 {"declaration":3,"configuration":{"action":{"value":[1]}},"flows":{"out":{"node":5}}},
                 {"declaration":3,"configuration":{"action":{"value":[9]}},"flows":{"out":{"node":5}}},
                 {"declaration":2,"configuration":{"message":{"value":["never"]}}}])"));
    nrgltf::Runtime runtime(model, &scene);
    std::vector<std::string> log;
    runtime.on_log = [&](int, std::string_view message) { log.emplace_back(message); };
    runtime.tick(0);
    runtime.set_input(0, 2, true, 1, 0);
    runtime.set_input(1, 0, true, 1, 0);
    runtime.set_input(9, 0, true, 1, 0);
    runtime.tick(0.5);
    runtime.tick(0.25);
    CHECK(log.empty());
    runtime.set_input(0, 2, false, 0, 0);
    runtime.tick(0.25);
    CHECK(log == std::vector<std::string>({"held 0.75 by 2, now false [0, 0]"}));
    // once the graph enables action 1, its next press is heard
    CHECK(scene.set("/extensions/NRG_interactivity_input/actions/1/enabled", nrgltf::Value::of_bool(true)));
    runtime.set_input(1, 0, false, 0, 0);
    runtime.set_input(1, 0, true, 1, 0);
    runtime.tick(0.1);
    CHECK(log.size() == 2 && log.back() == "never");
}

void test_ui() {
    const std::string asset = R"({"nodes":[{},{}],"extensions":{"NRG_interactivity_ui":{"locales":["en","is"],
        "strings":[{"text":["Mara","Mara"]},{"text":["You came back.","Þú komst aftur."]},{"text":["Yes"]},{"text":["No","Nei"]}],
        "speakers":[{"name":0,"node":1},{"name":9}]}}})";
    const nrgltf::UiData ui = nrgltf::read_ui(asset);
    CHECK(ui.locales.size() == 2 && ui.strings.size() == 4 && ui.strings[1][1] == "Þú komst aftur." && ui.strings[2][1].empty());
    CHECK(ui.speakers.size() == 2 && ui.speakers[0].name == 0 && ui.speakers[0].node == 1 && ui.speakers[1].name == -1 && ui.speakers[1].node == -1);
    CHECK(nrgltf::read_ui("{}").strings.empty());

    // on start: say line 1 as speaker 0 for two seconds, then ask "Yes" / (empty) / "No" (disabled) / "No" and log the answer
    const std::string ext = R"("extension":"NRG_interactivity_ui",)";
    const nrgltf::Graph model = nrgltf::read_interactivity(graph(R"("types":[{"signature":"bool"},{"signature":"int"},{"signature":"float"},{"signature":"ref"}],
        "declarations":[{"op":"event/onStart"},
            {"op":"ui/showLine",)" + ext + R"("inputValueSockets":{"text":{"type":1},"speaker":{"type":1},"duration":{"type":2}}},
            {"op":"ui/showChoices",)" + ext + R"("inputValueSockets":{"prompt":{"type":1},"text0":{"type":1},"text1":{"type":1},"text2":{"type":1},"text3":{"type":1},
                "enabled0":{"type":0},"enabled1":{"type":0},"enabled2":{"type":0},"enabled3":{"type":0},"timeout":{"type":2}},"outputValueSockets":{"choice":{"type":1}}},
            {"op":"debug/log"},
            {"op":"ui/showPrompt",)" + ext + R"("inputValueSockets":{"node":{"type":3},"text":{"type":1},"action":{"type":1}}},
            {"op":"pointer/get"}],
        "nodes":[{"declaration":0,"flows":{"out":{"node":2}}},
            {"declaration":5,"configuration":{"pointer":{"value":["/extensions/NRG_interactivity_ui/lineActive"]},"type":{"value":[0]}}},
            {"declaration":1,"values":{"text":{"type":1,"value":[1]},"speaker":{"type":1,"value":[0]},"duration":{"type":2,"value":[2]}},"flows":{"done":{"node":3},"err":{"node":6}}},
            {"declaration":2,"values":{"prompt":{"type":1,"value":[-1]},"text0":{"type":1,"value":[2]},"text1":{"type":1,"value":[-1]},"text2":{"type":1,"value":[3]},
                "text3":{"type":1,"value":[3]},"enabled0":{"type":0,"value":[true]},"enabled1":{"type":0,"value":[true]},"enabled2":{"type":0,"value":[false]},
                "enabled3":{"type":0,"value":[true]},"timeout":{"type":2,"value":[5]}},"flows":{"chosen":{"node":4},"timeout":{"node":4},"err":{"node":6}}},
            {"declaration":3,"configuration":{"message":{"value":["picked {c}, line {a}"]}},"values":{"c":{"node":3,"socket":"choice"},"a":{"node":1,"socket":"value"}},"flows":{"out":{"node":5}}},
            {"declaration":4,"values":{"node":{"type":3,"value":["/nodes/1"]},"text":{"type":1,"value":[2]},"action":{"type":1,"value":[-1]}},"flows":{"err":{"node":6}}},
            {"declaration":3,"configuration":{"message":{"value":["err"]}}}])"));

    std::vector<std::string> shown;
    nrgltf::UiHost host;
    host.show_line = [&](const nrgltf::LineRequest& line) { shown.push_back(std::format("line {} by {} for {}", line.text, line.speaker, line.duration)); };
    host.hide_line = [&] { shown.emplace_back("hide line"); };
    host.show_choices = [&](const nrgltf::ChoicesRequest& choices) {
        shown.push_back(std::format("ask {} {}{}{}{} for {}", choices.text[3], choices.enabled[0], choices.enabled[1], choices.enabled[2], choices.enabled[3], choices.timeout));
    };
    host.hide_choices = [&] { shown.emplace_back("hide choices"); };
    host.show_prompt = [&](int node, int text, int action) { shown.push_back(std::format("prompt {} {} {}", node, text, action)); };

    nrgltf::Scene scene(nrgltf::read_scene(asset));
    const auto play = [&](bool with_host) {
        shown.clear();
        auto runtime = std::make_unique<nrgltf::Runtime>(model, &scene, std::span<const nrgltf::Animation>(), &ui);
        if (with_host) { runtime->ui_host = &host; }
        return runtime;
    };
    std::vector<std::string> log;
    const auto listen = [&](nrgltf::Runtime& runtime) { log.clear(); runtime.on_log = [&](int, std::string_view message) { log.emplace_back(message); }; };

    // the line times out, the player picks the last option
    auto runtime = play(true);
    listen(*runtime);
    runtime->tick(0);
    CHECK(shown == std::vector<std::string>({"line 1 by 0 for 2"}));
    CHECK(!runtime->choose(0));
    runtime->tick(1);
    runtime->tick(1);
    CHECK(shown.size() == 3 && shown[1] == "hide line" && shown[2] == "ask 3 truefalsefalsetrue for 5");
    // empty, disabled and out-of-range slots cannot be picked
    CHECK(!runtime->choose(1) && !runtime->choose(2) && !runtime->choose(4) && !runtime->dismiss_line());
    CHECK(runtime->choose(3) && !runtime->choose(3));
    runtime->tick(0.1);
    CHECK(log == std::vector<std::string>({"picked 3, line false"}));
    CHECK(shown.size() == 4 && shown[3] == "prompt 1 2 -1");

    // the player dismisses the line early, then lets the question time out
    runtime = play(true);
    listen(*runtime);
    runtime->tick(0);
    CHECK(runtime->dismiss_line());
    runtime->tick(0.1);
    runtime->tick(5);
    runtime->tick(0.1);
    CHECK(shown.size() == 4 && shown[1].starts_with("ask") && shown[2] == "hide choices");
    CHECK(log == std::vector<std::string>({"picked -1, line false"}));

    // with nobody to show it, the request cannot start
    runtime = play(false);
    listen(*runtime);
    runtime->tick(0);
    CHECK(log == std::vector<std::string>({"err"}) && shown.empty());
}

void test_linked_assets() {
    const std::string asset = R"({"extensions":{"NRG_interactivity_scene":{
        "assets":[{"uri":"rooms/b.glb","name":"B"},{"uri":"https://example.com/c.glb"},{"uri":"/abs.glb"},{}],
        "shared":[{"name":"visits","signature":"int","value":[2]},{"name":"where","signature":"ref"},{"name":"flag","signature":"bool"},
                  {"name":"spot","signature":"float2","value":[1]}]}}})";
    const nrgltf::LinkData links = nrgltf::read_links(asset);
    CHECK(links.assets.size() == 4 && links.assets[0].usable && links.assets[0].name == "B" && !links.assets[1].usable && !links.assets[2].usable && !links.assets[3].usable);
    CHECK(links.shared.size() == 4 && links.shared[0].kind == nrgltf::TypeKind::Int && links.shared[0].initial.as_int() == 2);
    CHECK(links.shared[1].kind == nrgltf::TypeKind::Custom && links.shared[2].kind == nrgltf::TypeKind::Bool && !links.shared[2].initial.as_bool());
    // an initial value of the wrong size is not applied
    CHECK(links.shared[3].kind == nrgltf::TypeKind::Float2 && std::isnan(links.shared[3].initial.n[0]));
    CHECK(nrgltf::read_links("{}").assets.empty());

    // on start: count a visit, preload asset 0, log, then switch to it
    const std::string ext = R"("extension":"NRG_interactivity_scene",)";
    const nrgltf::Graph model = nrgltf::read_interactivity(graph(R"("types":[{"signature":"bool"},{"signature":"int"}],
        "declarations":[{"op":"event/onStart"},
            {"op":"scene/load",)" + ext + R"("inputValueSockets":{"asset":{"type":1}}},
            {"op":"scene/switch",)" + ext + R"("inputValueSockets":{"asset":{"type":1}}},
            {"op":"scene/getShared",)" + ext + R"("outputValueSockets":{"value":{"type":1}}},
            {"op":"scene/setShared",)" + ext + R"("inputValueSockets":{"value":{"type":1}}},
            {"op":"debug/log"},{"op":"math/add"},{"op":"pointer/get"},{"op":"pointer/set"}],
        "nodes":[{"declaration":3,"configuration":{"shared":{"value":[0]}}},
            {"declaration":6,"values":{"a":{"node":0,"socket":"value"},"b":{"type":1,"value":[1]}}},
            {"declaration":7,"configuration":{"pointer":{"value":["/extensions/NRG_interactivity_scene/assets/0/loaded"]},"type":{"value":[0]}}},
            {"declaration":7,"configuration":{"pointer":{"value":["/extensions/NRG_interactivity_scene/shared/2/value"]},"type":{"value":[0]}}},
            {"declaration":0,"flows":{"out":{"node":5}}},
            {"declaration":4,"configuration":{"shared":{"value":[0]}},"values":{"value":{"node":1,"socket":"value"}},"flows":{"out":{"node":6}}},
            {"declaration":8,"configuration":{"pointer":{"value":["/extensions/NRG_interactivity_scene/shared/2/value"]},"type":{"value":[0]}},
             "values":{"value":{"type":0,"value":[true]}},"flows":{"out":{"node":7},"err":{"node":10}}},
            {"declaration":1,"values":{"asset":{"type":1,"value":[0]}},"flows":{"done":{"node":8},"err":{"node":10}}},
            {"declaration":5,"configuration":{"message":{"value":["loaded {l}, visits {v}, flag {m}"]}},
             "values":{"l":{"node":2,"socket":"value"},"v":{"node":0,"socket":"value"},"m":{"node":3,"socket":"value"}},"flows":{"out":{"node":9}}},
            {"declaration":2,"values":{"asset":{"type":1,"value":[0]}},"flows":{"err":{"node":10}}},
            {"declaration":5,"configuration":{"message":{"value":["err"]}}}])"));

    std::vector<std::string> asked, log;
    nrgltf::SceneHost host;
    host.load_asset = [&](int index) { asked.push_back(std::format("load {}", index)); };
    host.switch_asset = [&](int index) { asked.push_back(std::format("switch {}", index)); };
    nrgltf::SharedValues session;
    const auto play = [&] {
        asked.clear();
        log.clear();
        auto runtime = std::make_unique<nrgltf::Runtime>(model, nullptr, std::span<const nrgltf::Animation>(), nullptr, &links, &session);
        runtime->scene_host = &host;
        runtime->on_log = [&](int, std::string_view message) { log.emplace_back(message); };
        return runtime;
    };

    auto runtime = play();
    CHECK(runtime->shared_value("visits")->as_int() == 2 && !runtime->shared_value("where") && !runtime->shared_value("nope"));
    runtime->tick(0);
    CHECK(asked == std::vector<std::string>({"load 0"}) && log.empty() && runtime->switched_to() == -1);
    runtime->tick(1);
    CHECK(log.empty() && !runtime->asset_loaded(9, true) && runtime->asset_loaded(0, true));
    runtime->tick(0.1);
    // the flag was written through its pointer, the count through the operations
    CHECK(log == std::vector<std::string>({"loaded true, visits 3, flag true"}));
    CHECK(asked.size() == 2 && asked[1] == "switch 0" && runtime->switched_to() == 0);
    runtime->tick(1);
    CHECK(log.size() == 1 && asked.size() == 2);

    // the next graph of the session finds the count where the last one left it; here loading fails
    runtime = play();
    CHECK(runtime->shared_value("visits")->as_int() == 3);
    CHECK(!runtime->set_shared_value("visits", nrgltf::Value::of_bool(true)) && runtime->set_shared_value("visits", nrgltf::Value::of_int(10)));
    runtime->tick(0);
    CHECK(runtime->asset_loaded(0, false));
    runtime->tick(0.1);
    CHECK(log == std::vector<std::string>({"err"}) && runtime->switched_to() == -1 && runtime->shared_value("visits")->as_int() == 11);

    // a host that answers from inside the call, and one that cannot load at all
    host.load_asset = [&](int index) { runtime->asset_loaded(index, true); };
    runtime = play();
    runtime->tick(0);
    runtime->tick(0.1);
    CHECK(log.size() == 1 && log[0].starts_with("loaded true, visits 12") && asked == std::vector<std::string>({"switch 0"}));
    host.load_asset = nullptr;
    runtime = play();
    runtime->tick(0);
    CHECK(log == std::vector<std::string>({"err"}) && asked.empty());
}

int main() {
    test_templates();
    test_operations();
    test_extension_object();
    test_literals();
    test_nodes();
    test_extension_operations();
    test_container();
    test_math();
    test_scene();
    test_scene_properties();
    test_runtime();
    test_animation_data();
    test_animation_playback();
    test_input();
    test_ui();
    test_linked_assets();
    if (failures == 0) { std::printf("all unit tests passed\n"); }
    return failures == 0 ? 0 : 1;
}
