# The Wi-Fi link

In a Zigbee mesh a message has several ways to go. This adds one: between a bridge and a ZigRouter of its network, over Wi-Fi. When a metal door closes between them, or the only router on the way loses its power, the bridge still reaches the devices around the ZigRouter, and hears what they report.

This is the protocol for that, version 1. The code is in `src/zr_relay.cpp`.

**Both have to be in the same Zigbee network**, the ZigRouter as a router of the bridge's own. Seeing each other on Wi-Fi isn't enough: ZigRouter only reaches devices of the network it is in. That is why the key is handed over by Zigbee, and why it is gone once ZigRouter joins another network.

## Who does what

**ZigRouter only carries.** It sends a device what the bridge gives it, and hands the bridge what devices send to ZigRouter. It doesn't know what the messages mean and repeats none by itself.

**The bridge chooses the way for each message**, by which one worked last, and not by the signal strength:

- Zigbee, as long as it works. It is faster and needs nothing else.
- Wi-Fi, once a message to the device was reported as undelivered, and from then on at once, without waiting for Zigbee to fail each time.
- Zigbee again, as soon as the bridge hears the device itself over Zigbee. What comes over the link doesn't count for that.

The strength a bridge sees is that of the last hop, so of the router in between, and it stays what it was at the last message when a door closes.

**Nothing is done twice.** An undelivered message may have arrived all the same, and only its confirmation got lost. So a command that already went out over Zigbee follows over Wi-Fi only if it may be done twice, as "on" and "off" may, and the bridge reads the device first: often it isn't needed any more. A toggle becomes "on" or "off" there, from what was known before. One that takes the link from the start goes as it is.

**A device that is gone costs no messages.** Routers, and that is what mains-powered lamps are, tell their neighbors every 15 s or so that they are there. ZigRouter looks into the list its radio keeps of them, and sends nothing to one that isn't there or has been silent for a minute or two.

## Setting it up, over Zigbee

On ZigRouter's own cluster 0xFCA0, endpoint 1, home automation profile, without a manufacturer code:

| Attribute | Type | |
|---|---|---|
| 0x0008 | string | Hostname |
| 0x0009 | uint32 | IPv4 address, `a.b.c.d` as `a << 24 \| b << 16 \| c << 8 \| d`; 0 when it isn't on the home network |
| 0x000A | uint8 | The newest version of this protocol it knows, 1 for now, and all before it; 0 when somebody switched it off on the ZigRouter. Older firmware answers 0x86, unsupported attribute |

**Command 0x00**, to the server, hands over the key: 16 random bytes that the bridge makes up, others for each ZigRouter. An empty one makes ZigRouter forget it.

- It is taken only from the coordinator, by unicast.
- The answer is a Default Response: 0x00 taken, 0x7E not from the coordinator or switched off, 0x85 another length, 0x01 not saved.
- The key belongs to the network. ZigRouter forgets it when it joins another one, and when the coordinator removes it. Somebody who takes it off the network on its own page and lets it join the same one again finds it still there.
- With a key, the periodic report that has the hostname has the address as well. A new address is reported at once.

Joining and the first key need the way over Zigbee, so both are done while it is open: with the door open, say, or before ZigRouter is carried to its place.

## Packets

UDP, to port 64672 (0xFCA0) of the ZigRouter, from any port of the bridge, which is where the answers go. Numbers are little-endian, IEEE addresses too, as on Zigbee.

| Bytes | |
|---|---|
| 2 | `ZR` |
| 1 | Version, 1 |
| 1 | Type; 0x80 and up are ZigRouter's |
| 8 | Session: the nonce of whoever gets the packet |
| 4 | Counter of whoever sends it: 1 and up in each session, higher with each new packet. The same packet sent again has the same one. ZigRouter counts its "heard" apart from its other packets |
| n | Body |
| 16 | The first 16 bytes of the HMAC-SHA256 of all before, with the key |

What isn't signed right, or has another length than it should, isn't answered, except a hello. A packet has at most 256 bytes. It is signed and not encrypted.

A bridge skips types, results and reasons it doesn't know, and whatever follows the state. So more can be added to version 1.

| Type | From | Body |
|---|---|---|
| 0x01 hello | bridge | Its nonce, 8 random bytes. Session 0, counter 0 |
| 0x81 welcome | ZigRouter | ZigRouter's nonce (8), state (14). Counter 0 |
| 0x02 ping | bridge | |
| 0x82 pong | ZigRouter | Counter of the ping (4), state (14) |
| 0x03 send | bridge | For how many ms it may still go out (2), IEEE address of the device (8), profile (2), cluster (2), endpoint (1), the message (1 to 82) |
| 0x83 result | ZigRouter | Counter of the send (4), result (1), LQI between the two (1) |
| 0x84 heard | ZigRouter | How many ms ago (4), short address (2), IEEE address (8; 0 when it isn't known), profile (2), cluster (2), endpoint (1), LQI (1), the message (1 to 100) |
| 0x04 got it | bridge | Counter of the "heard" (4) |
| 0x05 list | bridge | From which place on, 0 at first (1) |
| 0x85 neighbors | ZigRouter | Counter of the "list" (4), how many there are (1), from which place on (1), then up to 15 times: short address (2), IEEE address (8), LQI (1), relation (1) |
| 0x8E no link | ZigRouter | Why not (1), its IEEE address (8). Not signed |
| 0x8F unknown | ZigRouter | Counter of the packet (4). Its session is the one that packet had |

**State:** ZigRouter's IEEE address (8), which the bridge compares, as nothing else tells whose answer it is, short address (2), 1 when it is on its Zigbee network (1), signal of its Wi-Fi in dBm (1, signed; 0 when it is on a cable), for how many seconds the coordinator hasn't confirmed anything over Zigbee (2, 0xFFFF for longer or never).

**Relation:** 1 a child, 2 a neighbor, 3 a neighbor that has been silent for long, which gets no messages.

### Session

1. The bridge sends a hello, and the welcome has ZigRouter's nonce. The same hello, sent again, gets the same welcome. Each session takes a new nonce: a hello with the one of the running session isn't answered.
2. The session begins with the bridge's next packet, which carries that nonce. Send a ping at once. Until then an older session goes on, so that a hello somebody recorded changes nothing. A bridge that has had no answer for a while first asks in the session it has, by a ping with a new counter, and says hello after "unknown", or when nothing comes: the results of what is still out are in that session.
3. The bridge sends a ping every 60 s. ZigRouter takes the link for lost after 180 s without a packet, and answers to where the last new packet came from: a bridge with another address or port just goes on. A packet that is sent again doesn't count as new, so it sends a ping with a new counter at once.
4. "No link" answers a hello when there can't be one: 1 switched off on the ZigRouter, 2 no key, 3 signed with another key. As nobody signed it, anyone could have sent it: it is for what a page says. For 2 and 3 the bridge may hand over its key once more over Zigbee, but only when the nonce is that of its latest hello, and seldom: every 10 minutes at most, or every minute for the first five times after somebody chose this ZigRouter.
5. While ZigRouter looks for an update or downloads one it answers nothing. That takes seconds or minutes, and the session is still there afterwards, unless the update made it restart.
6. "Unknown" means that ZigRouter doesn't have that session: it has restarted or got another key, or the bridge itself has begun a newer one. In the first two cases the bridge says hello again. What became of a "send" that has no result yet, it can't find out any more, except when that very packet went out a single time and is the one answered with "unknown": then ZigRouter didn't look at it, and it may go out again as a new one. That holds for the session the bridge has open, or had until this "unknown" or another ended it. For one it has left by itself, an "unknown" may answer a second copy of a packet whose first was carried out.

### Send

The message is sent once, by unicast, to a neighbor or a child, and never with a search for a route. Its answer comes as "heard". Sequence numbers and all else in it are the bridge's; it is sent from endpoint 1, or 0 for the profile 0.

| Result | | Sent |
|---|---|---|
| 0 | Working on it: the same packet came twice | |
| 1 | Delivered: the device confirmed it, or answered it | yes |
| 2 | Undelivered. That takes some 5 s from when it went out, and 8 s at most | yes |
| 3 | Not near: not among the neighbors, silent for long, or a child that sleeps and would fetch the message too late | no |
| 4 | ZigRouter isn't on its Zigbee network | no |
| 5 | The time was over | no |
| 6 | Not allowed | no |
| 7 | Busy: 4 messages are out already | no |
| 8 | It came before and its result is forgotten, or its counter is more than 31 behind the newest | perhaps |

Without a result, the bridge sends the same packet again, after 0.3 s, 0.6 s and so on. Only the time that is left may be shorter in it. ZigRouter knows which of the last 32 counters came, and the results of the last 8 messages, or of 4 when 4 others are out: it does none twice, and one that was lost is still a new one when it comes after others.

- **A message that has no result is never sent again as a new packet**, with another counter or in another session. It may have gone out.
- **Nothing else goes to that device, on either way, until the result is there** or the time for it is over: the ms it was given and 8 s. Otherwise the two could change places.
- **To settle it sooner, the bridge sends the same packet with 0 ms left.** "The time was over", or another result that means "not sent": it never went out, and won't, even when the first packet still arrives. For "working on it" it asks again. Any other result tells what became of it.

The time counts from when the packet arrived. A ZigRouter that was busy with something else can't tell when that was, and counts from when it last looked.

While ZigRouter reads the lists of its neighbors and children anew, which takes a moment every 20 s, a message to a device that it doesn't find waits, as long as its time allows.

**Not allowed** are longer messages, other profiles than 0x0104 and 0, and, because it isn't for others to carry or isn't to be read on Wi-Fi: firmware (cluster 0x0019), commissioning and keys (0x0015, 0x0021, 0x0800, 0x1000), door locks (0x0101) and the keypads of alarms (0x0501), and of the profile 0 all but Bind, Unbind (for a binding from that device to this ZigRouter) and Mgmt_Bind. Messages to groups and to all go over Zigbee only.

### Heard

ZigRouter hands over

- what devices send to its endpoint 1, except the coordinator's and what is for its own clusters;
- the answers to Bind, Unbind and Mgmt_Bind, with the profile 0 and the endpoint 0.

It keeps up to 6 messages for a minute and sends each again until the bridge confirms it, with the same counter. The bridge remembers which of the last 128 it had: it confirms each copy and uses one. In a new session those that weren't confirmed come again with new counters. How old a message is gets worked out each time it is sent, from when the radio handed it over, so the bridge can tell one that is older than what it heard over Zigbee meanwhile. **The bridge doesn't act on a command or a button's report that is more than 10 s old**, as nobody expects it any more. What a device says of its state is used whatever its age. The endpoint is the device's own. The IEEE address is missing only when the device is neither a neighbor nor a child.

A Default Response that a device asks for comes from the ZigRouter, so the bridge sends none. ZigRouter gives it only for a message that it keeps: not without a key, not while it is switched off or updates, and not for what isn't carried.

**List.** The answer waits while the list is read anew. The list may have changed from one part to the next, and then its total differs: the bridge begins again.

**Reports.** A router doesn't see what it only passes on: that is so in Zigbee. So a device that is to be heard over the link gets a second binding, for each cluster it reports, to ZigRouter's IEEE address and endpoint 1. The bridge has it made when somebody chooses the ZigRouter for that device, by a "send" of Bind, and undone before it drops the ZigRouter or its key. That Unbind may go through the ZigRouter it is about, also when another one was chosen meanwhile: with the way over Zigbee closed there is no other. So the old one keeps its key until then, but for a day at the most, and not at all once it is no longer one of the bridge's devices. What is left to undo after that waits for the way over Zigbee. The reporting itself is set up already.

A binding outlives everything: the bridge remembers which ones it had made and which it still has to undo. A device that reports to a ZigRouter that is gone sends messages for nothing.

The device then reports to both, whether the way over Zigbee is open or not, and the bridge takes each report once: when Zigbee works, it gives the other copy a second to arrive.

ZigRouter's own report comes this way too, when the coordinator didn't confirm it.

## When an address changes

- **The bridge's own** doesn't matter, as above.
- **ZigRouter's** is reported over Zigbee, and once more when the link has been lost for 180 s, so that the bridge can look for it at once. While that way is closed, the bridge asks for the hostname it knows, `<hostname>.local`, by mDNS: one question to 224.0.0.251, port 5353, from a port of its own, which ZigRouter answers directly. That works within one network segment.
- **The old one may belong to another device by then.** It doesn't have the key, so it can't answer.

## On other routers

Nothing here needs a ZigRouter in particular. A router of another make offers the same with

- cluster 0xFCA0 on endpoint 1, with attributes 0x0009 and 0x000A and command 0x00. A bridge goes by attribute 0x000A and not by the model;
- the packets above on the same port, with the same limits, and with the same refusals;
- its hostname in attribute 0x0008, answered for over mDNS.

## Examples

With the key `101112131415161718191A1B1C1D1E1F`, the nonces `B1B2B3B4B5B6B7B8` (bridge) and `A1A2A3A4A5A6A7A8` (ZigRouter), and a device `00124B00DEADBEEF`:

| Packet | |
|---|---|
| hello | `5a520101000000000000000000000000b1b2b3b4b5b6b7b813cd37bd5c9fb2dbb337dce3d973cc15` |
| welcome | `5a520181b1b2b3b4b5b6b7b800000000a1a2a3a4a5a6a7a80df0feca004b12007c3a01c00c00c0dd0370883e3381c6a390c3c02061f8` |
| ping, the first packet | `5a520102a1a2a3a4a5a6a7a801000000efcbd063be4fb47c1ed0ef21bab9a832` |
| send: "toggle" to endpoint 1, within 3 s | `5a520103a1a2a3a4a5a6a7a802000000b80befbeadde004b12000401060001014202e9e9de7d5cf4fce7caff440cbbe4092d` |
| result: delivered, LQI 165 | `5a520183b1b2b3b4b5b6b7b8020000000200000001a5d2358a24f09c131dedfa24df2b416bea` |
| heard: a report, 40 ms ago | `5a520184b1b2b3b4b5b6b7b803000000280000006e5defbeadde004b12000401060001a518070a00001001929a33a2176ac196742748e60f29c6b5` |
| got it | `5a520104a1a2a3a4a5a6a7a80300000003000000a49fc15c74a850982f9a5a0bbd550278` |
