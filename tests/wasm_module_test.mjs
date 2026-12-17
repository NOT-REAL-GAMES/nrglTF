// SPDX-License-Identifier: Apache-2.0
// Loads the WebAssembly module the way a web page or a Node program would and plays a small graph:
// on start it sends the event "hello" with the number 42.
import { pathToFileURL } from 'node:url';

const { default: createNrgltf } = await import(pathToFileURL(process.argv[2]).href);
const m = await createNrgltf();

let failures = 0;
const check = (condition, what) => { if (!condition) { failures += 1; console.error(`FAILED: ${what}`); } };

const gltf = JSON.stringify({
  asset: { version: '2.0' },
  extensionsUsed: ['KHR_interactivity'],
  extensions: { KHR_interactivity: { graph: 0, graphs: [{
    types: [{ signature: 'int' }],
    events: [{ id: 'hello', values: { n: { type: 0 } } }],
    declarations: [{ op: 'event/onStart' }, { op: 'event/send' }],
    nodes: [
      { declaration: 0, flows: { out: { node: 1 } } },
      { declaration: 1, configuration: { event: { value: [0] } }, values: { n: { type: 0, value: [42] } } },
    ],
  }] } },
});

check(m.UTF8ToString(m._nrgltf_version_string()) === '0.1.0', 'version string');

const bytes = m.lengthBytesUTF8(gltf);
const data = m.stringToNewUTF8(gltf);
const out = m._malloc(4);
check(m._nrgltf_asset_load_memory(data, bytes, out) === 0, 'asset loads');
const asset = m.getValue(out, '*');
m._free(data);
check(m._nrgltf_asset_interactivity_status(asset) === 1, `graph is valid: ${m.UTF8ToString(m._nrgltf_asset_interactivity_error(asset))}`);

check(m._nrgltf_runtime_create(asset, out) === 0, 'runtime is created');
const runtime = m.getValue(out, '*');
m._free(out);

// void (*)(void* user, const char* id, const char* const* value_ids, const nrgltf_value* values, size_t count)
const received = [];
const callback = m.addFunction((user, id, valueIds, values, count) => {
  // nrgltf_value starts with its type (an int) followed, at offset 8, by sixteen doubles
  received.push({ id: m.UTF8ToString(id), count, name: m.UTF8ToString(m.getValue(valueIds, '*')), number: m.getValue(values + 8, 'double') });
}, 'viiiii');
m._nrgltf_runtime_set_event_callback(runtime, callback, 0);
check(m._nrgltf_runtime_tick(runtime, 0) === 0, 'tick');
check(received.length === 1 && received[0].id === 'hello' && received[0].name === 'n' && received[0].number === 42,
  `event received: ${JSON.stringify(received)}`);

// a file that is not glTF is refused with a result code, not a trap
const junk = m.stringToNewUTF8('not json');
const refused = m._malloc(4);
check(m._nrgltf_asset_load_memory(junk, 8, refused) !== 0, 'junk is refused');
m._free(junk);
m._free(refused);

m._nrgltf_runtime_destroy(runtime);
m._nrgltf_asset_destroy(asset);
m.removeFunction(callback);

if (failures === 0) { console.log('WebAssembly module test passed'); }
process.exit(failures === 0 ? 0 : 1);
