# MeshCore on Linux

Runs the firmware as a normal program on a Linux computer that has an SX1262 on its SPI
bus: a Raspberry Pi with a LoRa HAT, an M5Stack CardputerZero with the LoRa Cap, and
similar boards. The node is the same code as on a microcontroller. The parts that differ
are small:

| Part | On Linux |
|---|---|
| Arduino API | `arch/linux`: a small subset on spidev, the GPIO character device and POSIX files. No external framework. |
| Radio | RadioLib, as on every board. The pins are settings, not build flags. |
| Storage | A directory (`--data-dir`), with the same files as the flash filesystem of other boards. |
| Clock | The clock of the operating system. |
| Console | The terminal (stdin and stdout), for the CLI of the repeater (`linux_repeater_`) and the room server (`linux_room_server_`). |
| Companion link | TCP (`linux_companion_radio_tcp`), with the framing of the Ethernet boards. `linux_companion_radio_ble_` adds Bluetooth LE through BlueZ. |

## Build

On the computer itself, or on any Linux of the same architecture:

```sh
sudo apt install build-essential python3-venv
python3 -m venv ~/pio && ~/pio/bin/pip install platformio
~/pio/bin/pio run -e linux_companion_radio_tcp
sudo install .pio/build/linux_companion_radio_tcp/program /usr/local/bin/meshcore-companion
```

The environments are `linux_repeater_`, `linux_room_server_`, `linux_companion_radio_tcp` and
`linux_companion_radio_ble_` (see Bluetooth).
The underscore at the end keeps an environment out of the automatic firmware builds of the
project, as for other boards.

It needs a kernel with the GPIO character device v2 (Linux 5.10 or later) and `spidev`.
There are no library dependencies besides the C++ runtime.

## Settings

`<program> [-c FILE] [-d DIR] [KEY=VALUE ...]`

Settings come from a file of `key = value` lines (default `/etc/meshcore/meshcore.conf`)
and from `KEY=VALUE` arguments, which override the file. See `meshcore.conf.example`.
The radio settings have the names that the other boards use as build flags, in lower
case, so a board definition can be copied from a `platformio.ini`:

| Setting | Default | Meaning |
|---|---|---|
| `spi_dev` | `/dev/spidev0.0` | SPI device of the radio |
| `gpio_chip` | `/dev/gpiochip0` | GPIO chip of the pins below |
| `lora_dio_1` | required | line of the radio's DIO1 (interrupt) |
| `lora_busy` | required | line of the radio's BUSY |
| `lora_reset` | `-1` | line of the radio's reset |
| `lora_nss` | `-1` | line of the chip select; `-1` when the kernel drives it |
| `sx126x_dio2_as_rf_switch` | `false` | DIO2 switches the antenna |
| `sx126x_dio3_tcxo_voltage` | `1.6` | DIO3 powers the TCXO, at this voltage |
| `sx126x_rxen`, `sx126x_txen` | `-1` | lines of an external RF switch |
| `sx126x_rx_boosted_gain` | `true` | |
| `sx126x_current_limit` | `140` | mA |
| `lora_freq`, `lora_bw`, `lora_sf`, `lora_cr` | `869.618`, `62.5`, `8`, `5` | radio settings of a new node |
| `lora_tx_power` | `22` | TX power of a new node, dBm |
| `advert_name` | by role | name of a new repeater or room server |
| `advert_lat`, `advert_lon` | `0.0` | position of a new repeater or room server |
| `admin_password` | `password` | admin password of a new repeater or room server |
| `room_password` | `hello` | guest password of a new room server |
| `tcp_bind` | `127.0.0.1` | address that the companion protocol listens on |
| `tcp_port` | `5000` | |
| `data_dir` | see below | identity, settings, contacts |
| `ble` | `true` | Bluetooth on (only in `linux_companion_radio_ble_`) |
| `ble_adapter` | `hci0` | Bluetooth adapter |
| `ble_pairing` | `justworks` | `justworks` or `passkey`, see Bluetooth |

The settings from `lora_freq` to `room_password` give a new node its first values, as the
build flags of the same names do on the other boards. Afterwards they are changed as on
every board, by a client or on the console, and the node keeps them with its preferences
in the data directory: once those are stored, they count and these settings do not. A
repeater and a room server send an advert when they start, so set the radio settings for
your region before the first start.

The data directory is `--data-dir`, else `data_dir`, else `$STATE_DIRECTORY` (set by
systemd), else `~/.local/state/meshcore`. It holds the private key of the node; the
program creates it with access for its user only, and refuses a directory that has other
files in it.

## Run as a service

`meshcore-companion.service` is an example unit: an own user, `/etc/meshcore` for the
settings and `/var/lib/meshcore` for the data.

```sh
sudo useradd --system --groups spi,gpio meshcore     # the groups of the SPI and GPIO devices
sudo install -D -m 640 -g meshcore variants/linux/meshcore.conf.example /etc/meshcore/meshcore.conf
sudo install -m 644 variants/linux/meshcore-companion.service /etc/systemd/system/
sudo systemctl enable --now meshcore-companion
```

## Repeater and room server

`linux_repeater_` and `linux_room_server_` are the programs of the other boards. Their
serial console is the terminal: start the program in a shell and type the commands of the
[CLI](../../docs/cli_commands.md). A service has no terminal. There the node is managed
over the air, by a client that logs in with the admin password, so set `admin_password`
(and `room_password`) before the first start. For the service, copy the example unit and
change `ExecStart`.

## Clients

The TCP port speaks the companion protocol, the same as the WiFi and Ethernet firmware.
It listens on the loopback address unless `tcp_bind` says otherwise, because the
protocol has no password. One client is connected at a time; a new one takes over.

## Bluetooth

`linux_companion_radio_ble_` is the TCP companion plus Bluetooth LE, for the phone apps. It
needs `libsystemd-dev` to build (`sudo apt install libsystemd-dev`), and BlueZ
(`bluetoothd`) at run time. The program does not open the adapter itself: it registers
the Nordic UART service, an advertisement (`MeshCore-<node name>`) and a pairing agent
with BlueZ on the system D-Bus, so the adapter stays usable for other programs. The user
of the service needs the permission to talk to BlueZ (on Debian: the group `bluetooth`),
and must be a user that the system D-Bus knows: with `DynamicUser=` that needs
`libnss-systemd`.

Pairing is not the same as on the microcontroller boards. There the node has a fixed PIN.
On Linux the kernel does the pairing and makes its own code, so the PIN of the node
(`ble_pin`) is not used:

- `ble_pairing = justworks` (default): the phone shows a Pair button, no code. The link
  is encrypted. Every device in range can pair while the node advertises.
- `ble_pairing = passkey`: BlueZ makes a new 6-digit code for each pairing. The program
  prints it (`BLE: pairing code 123456`, in the journal of the service) and the phone
  asks for it.

While the program runs, its agent is the default pairing agent of the computer.

A frame goes to all connected clients, Bluetooth and TCP, and each of them can send
commands (`MultiSerialInterface`, as on the boards with more than one interface).
