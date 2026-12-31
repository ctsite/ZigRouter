// SPDX-License-Identifier: GPL-3.0-or-later
// Decodes the messages main.cpp printed with zigbee-herdsman's own parser and
// the cluster and converters of zigbee2mqtt/zigrouter.mjs.
//   node check.mjs <zigbee-herdsman checkout> <typescript package> <log>
import assert from "node:assert";
import {existsSync, readFileSync} from "node:fs";
import {createRequire, registerHooks} from "node:module";
import {fileURLToPath, pathToFileURL} from "node:url";

const [, , herdsman, typescript, log] = process.argv;
const ts = createRequire(import.meta.url)(typescript);
const zcl = pathToFileURL(`${herdsman}/src/zspec/zcl/index.ts`).href;
// zigbee-herdsman-converters isn't installed here: its helpers are replaced by
// ones that only keep what they are given.
const stubs = {
    "zigbee-herdsman": `export * as Zcl from ${JSON.stringify(zcl)};`,
    "zigbee-herdsman-converters/lib/modernExtend": `
        export const deviceAddCustomCluster = (name, def) => ({name, def});
        export const numeric = (a) => a;
        export const text = (a) => a;`,
    "zigbee-herdsman-converters/lib/exposes": `
        const e = {withDescription: () => e, withCategory: () => e};
        export const access = {STATE: 1};
        export const presets = {text: () => e};`,
};
registerHooks({
    resolve(spec, ctx, next) {
        if (stubs[spec]) return {url: `data:text/javascript,${encodeURIComponent(stubs[spec])}`, shortCircuit: true};
        if (spec.startsWith(".") && ctx.parentURL?.startsWith("file:")) {
            const at = fileURLToPath(new URL(spec, ctx.parentURL)).replace(/\.js$/, "");
            for (const f of [`${at}.ts`, `${at}/index.ts`]) if (existsSync(f)) return {url: pathToFileURL(f).href, shortCircuit: true};
        }
        return next(spec, ctx);
    },
    load(url, ctx, next) {
        if (!url.endsWith(".ts")) return next(url, ctx);
        const options = {module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022};
        const source = ts.transpileModule(readFileSync(fileURLToPath(url), "utf8"), {compilerOptions: options}).outputText;
        return {format: "module", source, shortCircuit: true};
    },
});

const {Frame, Header, Clusters} = await import(zcl);
const {default: definition} = await import(new URL("../../zigbee2mqtt/zigrouter.mjs", import.meta.url));
const custom = definition.extend[0];
const clusters = {[custom.name]: custom.def};
assert(!Object.values(Clusters).some((c) => c.ID === custom.def.ID), "the cluster id is taken by the ZCL");

const seen = {basic: {}, report: null};
for (const line of readFileSync(log, "utf8").split("\n")) {
    // To the coordinator: what goes to other nodes is a bridge's, made up by the test.
    const tx = line.match(/^TX 0000 0104 (\w+) (\w+)$/);
    if (!tx) continue;
    const data = Buffer.from(tx[2], "hex"), id = Number.parseInt(tx[1], 16);
    const f = Frame.fromBuffer(id, Header.fromBuffer(data), data, clusters);
    console.log(f.cluster.name, f.command.name, JSON.stringify(f.payload));
    if (f.cluster.name === "genBasic" && f.command.name === "readRsp") {
        for (const r of f.payload) seen.basic[Object.values(f.cluster.attributes).find((a) => a.ID === r.attrId)?.name] = r.attrData;
    }
    if (f.cluster.name === custom.name && f.command.name === "report") {
        // The hostname follows the other attributes in a message of its own.
        seen.report = {...seen.report, ...Object.fromEntries(f.payload.map((r) => {
            const attr = Object.values(f.cluster.attributes).find((a) => a.ID === r.attrId);
            assert.equal(r.dataType, attr.type, `type of ${attr.name}`);
            return [attr.name, r.attrData];
        }))};
    }
}
assert.equal(seen.basic.modelId, definition.zigbeeModel[0]);
assert.equal(seen.basic.powerSource, 1);
assert.equal(seen.basic.swBuildId, "0.1.0");
const state = {};
for (const x of definition.extend.slice(1)) {
    if (x.fromZigbee) Object.assign(state, x.fromZigbee[0].convert(definition, {data: seen.report}));
    else {
        assert(x.attribute in seen.report, `${x.attribute} is not in the report`);
        state[x.name] = seen.report[x.attribute];
    }
}
console.log("state", JSON.stringify(state));
assert.equal(state.parent, "0x1111");
assert.equal(state.hostname, "ZigRouter-2nd-Floor-Hallway-0001");
assert.equal(state.parent_rssi, -61);
console.log("ok   decoded by zigbee-herdsman");
