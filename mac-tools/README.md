# Mac tools

Python tools that were the first implementation of the protocol. They are kept as the **reference implementation**
(the firmware's mesh code is tested against `mesh.py`) and as a way to control the lights from a computer.
The ESP32 remote does not need them.

```sh
make setup                  # from the repository root: creates .venv with the dependencies
make mac-cli ARGS="list"    # CLI, see light.py --help / the module docstring
make mac-web                # web app on http://localhost:8765
```

| File | |
|---|---|
| `mesh.py` | Bluetooth mesh: provisioning, network/transport layer, proxy link (bleak + cryptography) |
| `light.py` | command line: pair, on/off, brightness, temperature, status, rename, remove |
| `server.py`, `ui.html` | small web app (aiohttp) for several lights |
| `scan.py` | scan for nearby Bluetooth devices and flag ones that look like Tuya lights |
| `decode_snoop.py` | decode a Bluetooth HCI snoop log of the official app, given its mesh keys |

State (network keys and lights) is kept in `mesh_state.json` next to the scripts. **That file holds the network keys:**
never share or commit it (it is in `.gitignore`). A light accepts one Bluetooth connection at a time.
