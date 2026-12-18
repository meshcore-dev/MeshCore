# Updating your node over the air (OTA) — user guide

This guide is for **node operators**: how to update your MeshCore device's firmware over the radio, in
plain language. No cables, no programmer — your node can download a new firmware from a neighbour and
install it. (For the technical wire format, see [the OTA protocol spec](ota_protocol.md).)

> **Is my node supported?** OTA works on **ESP32** boards (e.g. Heltec V3) and on **nRF52** boards such as the
> **RAK4631** — nRF52 boards additionally need the special MeshCore OTA bootloader to *install* an update.
> Other boards build fine but can't self-update. See [Supported devices](#supported-devices) below.

---

## The important part first: it's safe

- **Nothing installs by itself.** Your node can *discover* and *download* an update in the background, but
  it only **installs** when you say so (unless you deliberately turn on auto-install — see below).
- **Bad downloads can't sneak in.** Every piece of the firmware is checked against a cryptographic
  fingerprint as it arrives, and the whole image is verified again before install. A corrupt or tampered
  download is rejected, not installed.
- **You choose who to trust.** Updates can be *signed* by their author. You can tell your node to only
  auto-install firmware signed by keys you've added.
- **It won't disrupt your mesh.** OTA traffic is always the **lowest priority** — your node only spends
  spare airtime on it, and the share it spends *giving* updates to others is capped (see
  [Seeding](#how-much-your-node-gives-back-seeding)). Messages and routing always come first; a busy node
  simply updates later. Think of it as *"eventually upgradable."*
- **It checks before it downloads, too.** The node reads an update's signed description first and refuses it
  — before storing anything — if it is built for different hardware, is a delta for a different firmware
  than the one you run, has a bad signature, or (for automatic updates) is not newer than what you have.
- **It can recover.** If an install ever fails, the node falls back to a safe recovery mode (you can
  re-flash a known-good firmware over USB) — it won't be left bricked. An update that did not take is
  remembered and **never retried automatically**.

---

## How to talk to your node

Connect to your node's **console** — usually a USB serial terminal at **115200 baud** (or whatever tool
you already use to manage the node). You type `ota ...` commands and the node replies in plain words.

A **WiFi companion** has no serial text console, so it offers one over the network instead: `nc <node-ip>
5002`, then type the same `ota ...` commands. That console is **open by default** (it is meant for a trusted
home/bench network); anyone who can reach the port can run any `ota` command. To lock it:

```
ota config consolepw <password>   # 1-16 characters, no spaces; new connections must then send: login <password>
ota config consolepw none         # open it again
```

The commands have short, friendly names (and most accept aliases, so you don't have to remember exact
spelling): type **`ota help`** any time to see the list, or just **`ota`** for a status summary.

---

## Common tasks

### 1. See what I'm running and whether anything is going on

```
ota status
```

Shows your current firmware, your node's hardware tag and update "target" (its hardware/role id), whether a
download is in progress (and, if an update was **refused**, why — for example `bad signature`, `signer not
in allowlist`, `built for different hardware`, `full image: this device needs a delta`, `delta is not for
the running firmware`), whether your node is giving updates to others (`serving:` `off`, `on`, `super`,
`busy`), and how many trusted keys it holds. On an nRF52 it also shows whether its bootloader can install
updates (`bl:apply`) or not (`bl:NONE`).

For a denser admin view — your firmware's content id (`mid`) **and** its body hash, the fingerprint of the
set you're serving, live download progress, and the current policy — use:

```
ota stats
```

On a remote node this is **admin-only** (the remote command console requires the admin password) — send it
from the app's repeater command screen, or the WiFi/serial OTA console.

### 2. Find updates available near me

```
ota ls
```

Your node asks around and lists the firmware updates other nodes nearby are offering, in plain words —
each with a **number**, its version, whether it's a full image or a small delta, how many nodes have it,
and how recently it was seen. For example:

```
Updates nearby (2 src) — `ota get <#>` to download:
 1) v1.2.3 delta [yours] 3n* 5s
 2) v1.2.0 full [hw D1B29B18] 1n 12s [downloading]
```

Each row shows the version, full-vs-delta, **whether it fits your node**, how many nodes have it (`3n` =
three nodes offer it; a `*` means at least one of them is a [super seeder](#running-a-super-seeder)), and how
long ago it was seen. The fit marker:

- **[yours]** — built for your exact hardware **and** role; safe to install.
- **[hw 1A2B3C4D]** — built for a different board or role (the number is its target id). Don't install it.
  To see which board that is, run `python tools/mota/gen_targets.py 1A2B3C4D` in a checkout of the firmware.
- **[?]** — can't tell (a build with no target id set, e.g. a bare IDE build rather than a release build).

Run it again after a few seconds — discovery happens in the background, so the list fills in. Nothing is
downloaded yet; this is just looking around. (`ota neighbors` / `ota updates` also work.)

### 3. Download an update

Pick one from the list by its **number**, and say **where** to put it:

```
ota pull 1 flash            # stage it in this node's flash, to install here
ota pull 1 folder           # capture it onto a connected motatool folder as <id>.mota (don't install here)
ota pull 1 folder validate  # same capture, warm-started from a motatool --seed build (much faster; below)
```

The destination is required — `ota pull 1` on its own just shows the choices. **`flash`** is always
available (stage here, then `ota install`). **`folder`** appears only while a `motatool serve` link is
attached (it shows the link, e.g. `folder: tcp 192.168.4.5`); it streams the firmware straight onto the
host folder — nothing is staged on this node. That's how you grab an **exact copy of another device's
firmware** off the mesh (to a `.mota` file) so you can later build a *delta* against firmware you don't
otherwise have. (`ota get` is an alias.)

**`validate` (warm-start, advanced).** Capturing a full image over the radio is slow. If you have a
*similar* build on the computer (e.g. a fresh recompile of the same firmware), run motatool with
`--seed <that.mota>` and add **`validate`**: the node fetches just the target's block fingerprints, keeps
every block your seed already matches, and pulls over the radio only the handful that actually differ —
turning a ~30-minute capture into seconds. The result is still a byte-exact, verified copy of the target.

*Where the seed comes from:* it is the **`--seed <file>` you pass to `motatool serve`** — **not** a file you
drop into the capture (`--dir`) folder, which is only the destination and starts empty. There is exactly one
configured seed. When you run `... folder validate`, the node asks motatool to begin the capture and motatool
stamps that seed's payload into the fresh `.part` in the same step — so it is always the file you named, with
no guessing. **`validate` is the switch:** a plain `folder` pull ignores any seed and fetches from scratch;
re-running a `validate` pull re-begins fresh (it never resumes a stale partial). Nothing about the seed is
trusted — every kept block is checked against the target's own fingerprints, so a mismatched or missing seed
just means those blocks are fetched over the radio (correct result, only slower).

The node fetches in the background, **at low priority**, a piece at a time — possibly from several
neighbours at once. Check progress with `ota status`. You can keep using your node normally meanwhile.

If a `folder` pull loses its link mid-transfer, `ota status` shows **paused** — the host keeps the
partial and the pull resumes (filling only what's missing) the moment you reconnect motatool; it never
falls back to flash. To **stop** a download you no longer want:

```
ota cancel
```

### 4. Install a downloaded update

Once `ota status` shows the download is **ready to install**:

```
ota install
```

The node verifies the firmware one last time, and if everything checks out it installs it and **reboots
into the new version**. If the check fails, it tells you why and does **not** install. `ota install` only
installs a finished download that was stored in this node's own flash (`ota pull ... flash`) — never a copy
captured to a computer folder. An **unsigned** image installs only with this explicit command — never
automatically. A **signed** image must have a valid signature **and** its signer must be in your trusted list
(see below), otherwise the node refuses it.

After it reboots, run `ota status` to confirm the new version. On an ESP32 the new firmware runs "on trial"
for the first minute: if it crashes or resets before then, the node goes back to the previous firmware by
itself.

### 5. If something goes wrong

- A download that stalls or gets interrupted just **resumes** later, or you can `ota cancel` and try again.
- If an **install** fails, the node won't boot a broken image — it lands in **recovery mode**:
  - **RAK4631 / nRF52:** it appears as a USB drive; drag a known-good firmware `.uf2` onto it to recover.
  - **ESP32:** it keeps the previous firmware in the other slot and rolls back.
- An update that failed to install is remembered: automatic download and install skip it from then on (you
  can still install it by hand).
- On an **nRF52**, `ota install` says "update the bootloader first" when the node's bootloader can't apply
  updates — see [Supported devices](#supported-devices).
- When in doubt, you can always re-flash over USB the normal way.

---

## Optional: let it update automatically

By default your node only *discovers* updates — it won't download or install on its own. If you want more
automation (e.g. for a remote node you can't easily reach), you can opt in. These settings are saved.

```
ota config autofetch any        # auto-DOWNLOAD any compatible update for this node (still won't install)
ota config autofetch signed     # auto-download only signed updates
ota config autofetch off        # back to manual (default)

ota config autoinstall trusted  # auto-INSTALL a downloaded update IF it's signed by a key you trust
ota config autoinstall off      # never auto-install (default)

ota config advert 1440          # re-advertise this node every N minutes (default 1440 = 24h)
ota config advert 0             # disable periodic re-advertise (still advertises briefly at boot)

ota config hops 3               # how far OTA travels: accept from / relay up to N repeater hops (default 3)
ota config hops 0               # only exchange OTA with directly-connected nodes (never relay)

ota config                      # show the current settings
```

Automatic download is deliberately picky: it only takes an update built for **your own board and role**, with
a version **strictly newer** than the one you run, that passes the safety checks listed at the top (and, with
`autofetch signed`, is signed by a key you trust). Automatic install additionally needs the update to be
signed by a trusted key, to declare a hardware tag matching your node, and not to be one that failed to
install before. A download that is finished is never replaced by a newer advert — it waits for you to install
or cancel it.

Recommended for most people: leave both **off** and update by hand. Use `autoinstall trusted` only once
you've added the signer's key (next section) and you trust them to push updates unattended.

---

## Optional: only trust updates from specific people

If you'll use auto-install, tell your node which signing keys to trust. The firmware author shares their
**public** key (a hex string); you add it:

```
ota key add <public-key-hex>    # trust this signer
ota key list                    # show trusted signers
ota key rm <public-key-hex>     # stop trusting one
```

Only updates signed by a trusted key are eligible for auto-install. A signed update from a key you have not
added is refused even by a manual `ota install`; an **unsigned** update can still be installed by hand with
`ota install`, on your own responsibility.

---

## Sharing updates with others (advanced)

### Relay a folder of firmware from a computer

If your node is connected to a computer (e.g. a gateway on a Raspberry Pi), it can **hand out** a whole
folder of firmware files to the mesh — without storing them itself. Useful for seeding a new release to a
remote area.

1. Put the firmware files (`.mota` files — see below) in a folder on the computer.
2. Install the helper tool once — the standalone `motatool` CLI (<https://github.com/vk496/motatool>) —
   then point it at your node and the folder — over the node's **USB serial**, or over **WiFi** if it's
   an ESP32 companion on your network:
   ```
   git clone https://github.com/vk496/motatool && cargo install --path ./motatool
   # over USB serial:
   motatool serve --dir ./my_firmware/ --serial /dev/ttyACM0 -v
   # …or over WiFi (ESP32 companion): the seeder is on a DEDICATED port (5001), separate from the
   # phone-app port (5000), so a phone can stay connected while you serve:
   motatool serve --dir ./my_firmware/ --tcp 192.168.1.50:5001 -v
   ```
   It answers the node's requests; your node then advertises those updates to neighbours, who can
   `ota get` them like any other. (A WiFi node prints its IP + seeder port to the serial log on connect.
   Details: <https://github.com/vk496/motatool>.)

To stop, just stop the daemon — over WiFi the node auto-detaches when the connection closes; over USB you
can also run `ota folder off` on the node. `ota folder` on its own lists what your node is offering.

### Everyone helps share

You don't have to be a gateway to help. Once **any** node finishes downloading an update, it automatically
offers it to *its* neighbours too. So a new firmware spreads outward node-to-node, instead of everyone
hammering the one node that had it first — and no node is ever overloaded, because all of this stays
lowest-priority.

A node can offer several updates at once — its own firmware, every image of an attached `motatool` folder,
and a finished download it is passing on. Each of those takes one "slot", and a node offers at most 12 of
them. (The `3n` in `ota ls` counts nodes, not slots.)

### How much your node gives back (seeding)

Handing updates to others costs airtime, so it is capped. Your node's **seed mode** decides how generous it
is; the setting is saved:

```
ota config seed normal          # default: serve neighbours within a small airtime budget (10% of airtime)
ota config seed off             # fetch-only: never advertise or serve (e.g. a battery/solar node at the edge)
ota config seed super           # a dedicated distributor: large budget (50% of airtime), preferred by others
ota config airtime 25           # set the serve budget yourself, 1-100% of airtime
ota config airtime auto         # back to the default for the seed mode
```

The budget is a bucket of airtime that refills over time. When it runs empty the node simply stops answering
requests for a while (and tells the mesh it is busy), so a node at the heart of the network can't be worn
down by a firmware roll-out. Downloading nodes ask one holder at a time, prefer super seeders that aren't
busy, and fall back to any holder if theirs goes quiet.

### Running a super seeder

If you have a **mains-powered node in a well-placed spot** (a hilltop repeater, a roof gateway), you can make
it the place the rest of the mesh gets its updates from:

1. Switch it on: `ota config seed super`. It starts advertising itself as a super seeder; other nodes'
   `ota ls` then show a `*` next to updates it offers, and they pick it first as long as it isn't busy.
2. Make sure it has the update to give. A node always offers its own running firmware, and a finished
   download is passed on automatically (`ota pull <#> flash`, or `autofetch`). To seed firmware for *other*
   boards, attach a folder from a computer (see [Relay a folder](#relay-a-folder-of-firmware-from-a-computer)):
   `motatool serve --dir ./my_firmware/ --serial /dev/ttyACM0` (or `--tcp <ip>:5001` on a WiFi node).
3. Optionally raise the budget with `ota config airtime <1-100>` if the default 50% is more than you want.
4. Check it with `ota status` — `serving:super` — and `ota config`.

`ota config seed normal` turns it back into an ordinary node.

---

## Supported devices

OTA is built in by an allowlist, `tools/mota/ota_boards.txt`; nothing is wired per board. Run `ota status`
on your node — if it answers, your build has OTA.

**ESP32 boards** — every ESP32 variant has OTA, except builds whose flash layout has only one app slot
(an update could be downloaded but never installed) and the explicitly excluded `Meshimi_repeater_` and
`Meshimi_companion_radio_ble_` builds. ESP32 nodes can download, serve and install updates.

**nRF52 boards** — enabled per board in the allowlist. Installing on an nRF52 needs the **OTAFIX
bootloader** (the MeshCore OTA bootloader); a stock bootloader cannot apply an update. `ota status` shows
`bl:apply` when yours can and `bl:NONE` when it can't.

- Built around the RAK4631 bootloader: `rak4631`, `rak_wismesh_tag`, the GAT562 boards (`gat562_30s_mesh_kit`,
  `gat562_mesh_evb_pro`, `gat562_mesh_tracker_pro`, `gat562_mesh_watch13`) and `muziworks_r1_neo`.
- **Relay / seed only for now:** `heltec_t096` — no OTAFIX bootloader build exists for it yet, so it can
  carry and hand out updates but refuses to install one until a bootloader exists.
- Enabled, but the allowlist does not record whether a mOTA-capable bootloader exists for them (check `ota
  status`; without `bl:apply` they are relay / seed only): the T-Echo family (`lilygo_techo`,
  `lilygo_techo_card`, `lilygo_techo_lite`), `heltec_t114`, the Ikoka boards (`ikoka_handheld_nrf`,
  `ikoka_nano_nrf`, `ikoka_stick_nrf`), `promicro`, `t1000-e`, the ThinkNode boards (`thinknode_m1`,
  `thinknode_m3`, `thinknode_m6`), `wio-tracker-l1` (including its e-ink builds), `xiao_nrf52`,
  `sensecap_solar` and `minewsemi_me25ls01`.

nRF52 nodes can only install a small **delta** built against the firmware they currently run — never a full
image. RP2040 and STM32 boards have no OTA path yet.

Adding a board is one line in `ota_boards.txt` (nRF52) or nothing (ESP32); see the
[developer notes](ota_protocol.md#14-build-enablement).

---

## Where firmware files come from

OTA distributes **`.mota`** files — a packaged, verifiable firmware image (full image or a small "delta"
that only contains what changed). You get them by:

- **Downloading a build.** This fork publishes a rolling **`dev-latest`** release on GitHub with the
  current firmware for many boards, each accompanied by a `.full.mota` and a tiny `.delta.mota`. Grab the
  one for your board to test.
- **Building your own** with the `mota` packaging tool — see [tools/mota/README.md](../tools/mota/README.md)
  (this is for people distributing updates, not everyday operators).

---

## Quick reference

| I want to… | Command |
|---|---|
| List all commands | `ota help` |
| See my firmware + any download | `ota status` (or just `ota`) |
| Admin: ids/hashes + serving + policy | `ota stats` (admin-only remotely) |
| Find updates nearby | `ota ls` |
| Download update #1 to this node | `ota get 1 flash` |
| Cancel a download | `ota cancel` |
| Install a finished download | `ota install` |
| Turn on auto-download | `ota config autofetch any` |
| Turn on auto-install (trusted only) | `ota config autoinstall trusted` |
| Stop giving updates to others / become a super seeder | `ota config seed off` / `ota config seed super` |
| Limit the airtime spent serving | `ota config airtime <1-100\|auto>` |
| Password-protect the WiFi console | `ota config consolepw <pw\|none>` (then `login <pw>`) |
| Trust a signer | `ota key add <hex>` |
| Relay a folder (gateway) | `ota folder on` + the seeder daemon |
| List what I'm offering | `ota folder` |

(Older names still work too: `neighbors`/`updates` = `ls`, `pull` = `get`, `applydelta`/`apply` = `install`, `drop`/`stop` = `cancel`.)

---

## A few terms

- **Firmware** — the software running your node. Updating it can add features or fix bugs.
- **`.mota`** — a packaged firmware update file, with built-in integrity checks.
- **Target** — your node's hardware + role identity. Your node only auto-fetches updates built for the
  same target, so it won't grab firmware meant for a different board.
- **Delta** — a small update containing only the changes from your current firmware (faster to send than a
  full image). Your node rebuilds the complete firmware from it and verifies the result before installing.
- **Signed** — the update carries the author's cryptographic signature, so you can verify who made it.

For the full technical details (the file format and the radio protocol), see
[the OTA protocol spec](ota_protocol.md).
