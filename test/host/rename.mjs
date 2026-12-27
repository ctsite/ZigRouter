// SPDX-License-Identifier: GPL-3.0-or-later
// Runs zigbee2mqtt/zigrouter-rename.mjs against a stand-in for the parts of
// Zigbee2MQTT 2.x it uses (lib/eventBus.ts, lib/state.ts and the bridge's
// device/rename request).
import assert from "node:assert";
import {EventEmitter} from "node:events";
import Rename from "../../zigbee2mqtt/zigrouter-rename.mjs";

const IEEE = "0x00124b0000000001";

function start(vendor = "ZigRouter", name = IEEE, state = {}) {
    const bus = new EventEmitter(), requests = [];
    const entity = {name, ieeeAddr: IEEE, definition: {vendor}, isDevice: () => true};
    const report = (update) => {
        const from = state;
        state = {...state, ...update};
        bus.emit("stateChange", {entity, from, to: {...state}, update});
    };
    const eventBus = {
        onStateChange: (key, cb) => bus.on("stateChange", cb),
        emitMQTTMessage: ({topic, message}) => {
            assert.equal(topic, "home/zigbee/bridge/request/device/rename");
            const {from, to} = JSON.parse(message);
            assert.equal(from, IEEE);
            requests.push(to);
            entity.name = to;
            report({});  // the bridge publishes the state again under the new name
        },
        removeListeners: () => bus.removeAllListeners(),
    };
    const settings = {get: () => ({mqtt: {base_topic: "home/zigbee"}})};
    const ext = new Rename(null, null, null, null, eventBus, null, null, null, settings, {info() {}});
    ext.start();
    return {ext, entity, report, requests};
}
function check(what, got, want) {
    assert.deepEqual(got, want, what);
    console.log(`ok   ${what}`);
}

let z = start();
z.report({uptime: 5});
check("no hostname yet: no rename", z.requests, []);
z.report({hostname: "zigrouter-7c2e"});
check("the default hostname replaces a bare IEEE address", z.requests, ["zigrouter-7c2e"]);
z.report({hostname: "zigrouter-7c2e", uptime: 9});
check("the same hostname again: nothing", z.requests.length, 1);
z.report({hostname: "ZigRouter2F"});
check("a new hostname renames", z.entity.name, "ZigRouter2F");
z.entity.name = "Hallway";
z.report({hostname: "ZigRouter2F"});
check("a name given in Zigbee2MQTT stays", z.entity.name, "Hallway");
z.report({hostname: "upstairs"});
check("until the hostname changes", z.entity.name, "upstairs");
z.report({hostname: "zigrouter-7c2e"});
check("back to the default hostname", z.entity.name, "zigrouter-7c2e");
z.ext.stop();
z.report({hostname: "late"});
check("stopped: no rename", z.entity.name, "zigrouter-7c2e");

z = start("ZigRouter", "Hallway");
z.report({hostname: "zigrouter-7c2e"});
check("a default hostname doesn't replace a chosen name", z.entity.name, "Hallway");
z = start("Someone else");
z.report({hostname: "x"});
check("other vendors' devices are left alone", z.requests, []);
