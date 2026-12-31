// SPDX-License-Identifier: GPL-3.0-or-later
// Zigbee2MQTT external converter for ZigRouter.
//
// Copy it to data/external_converters/ (or paste it under Settings > Dev
// console > External converters) and restart Zigbee2MQTT. ZigRouter reports on
// its own schedule, set on its web page, so nothing is configured from here.
// Ids and types must match src/zr_zigbee.cpp.
import * as m from "zigbee-herdsman-converters/lib/modernExtend";
import * as exposes from "zigbee-herdsman-converters/lib/exposes";
import {Zcl} from "zigbee-herdsman";

const CLUSTER = "zigRouter";
const attribute = (name, ID, type) => ({name, ID, type});
const {UINT8, UINT16, UINT32, INT8, CHAR_STR} = Zcl.DataType;

const number = (name, attr, label, description, unit) =>
    m.numeric({name, cluster: CLUSTER, attribute: attr, label, description, unit, access: "STATE_GET", entityCategory: "diagnostic"});
const text = (name, attr, description) =>
    m.text({name, cluster: CLUSTER, attribute: attr, description, access: "STATE_GET", entityCategory: "diagnostic"});

// The parent is a 16-bit address; 0x0000 is the coordinator.
const parent = {
    isModernExtend: true,
    exposes: [
        exposes.presets
            .text("parent", exposes.access.STATE)
            .withDescription("Next hop toward the coordinator")
            .withCategory("diagnostic"),
    ],
    fromZigbee: [
        {
            cluster: CLUSTER,
            type: ["attributeReport", "readResponse"],
            convert: (model, msg) => {
                const node = msg.data.parent;
                if (node === undefined) return;
                return {parent: node === 0 ? "coordinator" : `0x${node.toString(16).padStart(4, "0")}`};
            },
        },
    ],
};

export default {
    zigbeeModel: ["ZBBridge"],
    model: "ZBBridge",
    vendor: "ZigRouter",
    description: "Zigbee router on a Sonoff ZBBridge",
    extend: [
        m.deviceAddCustomCluster(CLUSTER, {
            name: CLUSTER,
            ID: 0xfca0,
            attributes: {
                uptime: attribute("uptime", 0x0000, UINT32),
                parent: attribute("parent", 0x0001, UINT16),
                parentLqi: attribute("parentLqi", 0x0002, UINT8),
                parentRssi: attribute("parentRssi", 0x0003, INT8),
                children: attribute("children", 0x0004, UINT8),
                neighbors: attribute("neighbors", 0x0005, UINT8),
                firmware: attribute("firmware", 0x0006, CHAR_STR),
                zigbeeFirmware: attribute("zigbeeFirmware", 0x0007, CHAR_STR),
                hostname: attribute("hostname", 0x0008, CHAR_STR),
                // For bridges that use the Wi-Fi link (docs/wifi-link.md).
                address: attribute("address", 0x0009, UINT32),
                relay: attribute("relay", 0x000a, UINT8),
            },
            commands: {},
            commandsResponse: {},
        }),
        text("hostname", "hostname", "Hostname set on ZigRouter's web page"),
        number("uptime", "uptime", "Uptime", "Time since ZigRouter started", "s"),
        parent,
        number("parent_lqi", "parentLqi", "Parent LQI", "Link quality toward the parent"),
        number("parent_rssi", "parentRssi", "Parent RSSI", "Signal strength of the last message from the coordinator's side", "dBm"),
        number("children", "children", "Children", "End devices connected through ZigRouter"),
        number("neighbors", "neighbors", "Neighbours", "Routers in direct range"),
        text("firmware_version", "firmware", "ZigRouter firmware"),
        text("zigbee_firmware_version", "zigbeeFirmware", "EmberZNet version on the Zigbee module"),
    ],
};
