// SPDX-License-Identifier: GPL-3.0-or-later
// Zigbee2MQTT external extension for ZigRouter: a device's name, and with it
// its MQTT topic, follows the hostname set on ZigRouter's web page.
//
// Copy it to data/external_extensions/ (or paste it under Settings > Dev
// console > External extensions) and restart Zigbee2MQTT. It needs
// zigrouter.mjs, the external converter that reads the hostname.
//
// Only a change of hostname renames, so a name given in Zigbee2MQTT stays
// until the hostname is changed again. A hostname nobody chose replaces only
// the bare IEEE address.
const UNSET = /^zigrouter-[0-9a-f]{4}$/;

export default class ZigRouterRename {
    constructor(zigbee, mqtt, state, publishEntityState, eventBus, enableDisableExtension, restartCallback, addExtension, settings, logger) {
        this.eventBus = eventBus;
        this.settings = settings;
        this.logger = logger;
    }

    async start() {
        this.eventBus.onStateChange(this, ({entity, from, to}) => {
            const hostname = to.hostname;
            if (!entity.isDevice() || entity.definition?.vendor !== "ZigRouter") return;
            if (!hostname || hostname === from.hostname || hostname === entity.name) return;
            if (UNSET.test(hostname) && entity.name !== entity.ieeeAddr && entity.name !== from.hostname) return;
            this.logger.info(`Renaming '${entity.name}' to '${hostname}', its hostname on ZigRouter`);
            // The request the frontend's rename button sends, so topics, retained
            // messages and Home Assistant are taken care of.
            this.eventBus.emitMQTTMessage({
                topic: `${this.settings.get().mqtt.base_topic}/bridge/request/device/rename`,
                message: JSON.stringify({from: entity.ieeeAddr, to: hostname}),
            });
        });
    }

    async stop() {
        this.eventBus.removeListeners(this);
    }
}
