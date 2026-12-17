// SPDX-License-Identifier: Apache-2.0
#include "graph.hpp"
#include "templates.hpp"

#include <cstdio>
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

int main() {
    test_templates();
    test_operations();
    test_extension_object();
    test_literals();
    test_nodes();
    test_extension_operations();
    test_container();
    if (failures == 0) { std::printf("all unit tests passed\n"); }
    return failures == 0 ? 0 : 1;
}
