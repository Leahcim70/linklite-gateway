"""Control Linklite (Tuya SIG Mesh) lights from macOS.

    python light.py list
    python light.py pair [NAME]              # light must be in pairing mode (blinking)
    python light.py [-l LIGHT] on | off
    python light.py [-l LIGHT] brightness 1-100
    python light.py [-l LIGHT] temp 2700-6500    # kelvin, 2700 = warm, 6500 = cool
    python light.py [-l LIGHT] status
    python light.py -l LIGHT rename NEW_NAME
    python light.py -l LIGHT remove          # resets the light and forgets it

LIGHT is a light's name or its number from `list`; default is the first light.
"""
import asyncio
import sys

import mesh


def percent(arg):
    value = int(arg)
    if not 1 <= value <= 100:
        raise ValueError
    return value


def kelvin(arg):
    value = int(arg.lower().rstrip("k"))
    if not mesh.TEMP_MIN_K <= value <= mesh.TEMP_MAX_K:
        raise ValueError
    return value


async def run(cmd, args, light_key):
    state = mesh.load_state(create=(cmd == "pair"))
    if state is None:
        sys.exit("No lights yet. Put a light in pairing mode and run: python light.py pair")

    if cmd == "list":
        for i, light in enumerate(state["lights"], 1):
            print(f"{i}. {light['name']}  (address 0x{light['address']:04x})")
        if not state["lights"]:
            print("No lights yet. Put a light in pairing mode and run: python light.py pair")
        return

    if cmd == "pair":
        device = await mesh.find_unprovisioned()
        light, _ = await mesh.pair_light(state, device, name=args[0] if args else None)
        print(f"Paired as {light['name']!r}. Try: python light.py -l {light['name']!r} on")
        return

    try:
        light = mesh.find_light(state, light_key)
    except KeyError as e:
        sys.exit(str(e.args[0]))

    if cmd == "rename":
        light["name"] = args[0]
        mesh.save_state(state)
        print(f"Renamed to {args[0]!r}")
        return

    net = mesh.MeshNetwork(state)
    await net.connect()
    node = light["address"]
    try:
        if cmd == "status":
            s = await net.get_state(node)
            if s["power"] is None:
                sys.exit(f"{light['name']} did not report its status")
            print(f"{light['name']}")
            print(f"power:       {'ON' if s['power'] else 'OFF'}")
            print(f"brightness:  {s['brightness']}%")
            print(f"temperature: {s['temperature']}K")
            return
        if cmd == "remove":
            if light.get("dev_key"):
                await net.reset_node(light)
                print(f"{light['name']} was reset and is back in pairing mode")
            else:
                print(f"{light['name']} was paired by the phone app, so it can't be reset from here; "
                      "reset it by hand if needed")
            state["lights"].remove(light)
            mesh.save_state(state)
            return
        if cmd in ("on", "off"):
            ok = await net.set_onoff(node, cmd == "on")
        elif cmd == "brightness":
            ok = await net.set_brightness(node, args[0])
        else:  # temp
            ok = await net.set_temperature(node, args[0])
        label = cmd.upper() if not args else f"{cmd} {args[0]}"
        print(f"{light['name']}: sent {label}" + (" (light confirmed)" if ok else " (no confirmation from light)"))
    finally:
        await net.disconnect()


def parse_args(argv):
    light_key = None
    if len(argv) >= 2 and argv[0] in ("-l", "--light"):
        light_key, argv = argv[1], argv[2:]
    if not argv:
        raise ValueError
    cmd, args = argv[0], argv[1:]
    if cmd in ("list", "on", "off", "status", "remove") and not args:
        return cmd, [], light_key
    if cmd == "pair" and len(args) <= 1:
        return cmd, args, light_key
    if cmd == "rename" and len(args) == 1:
        return cmd, args, light_key
    if cmd == "brightness" and len(args) == 1:
        return cmd, [percent(args[0])], light_key
    if cmd == "temp" and len(args) == 1:
        return cmd, [kelvin(args[0])], light_key
    raise ValueError


if __name__ == "__main__":
    try:
        cmd, args, light_key = parse_args(sys.argv[1:])
    except ValueError:
        sys.exit(__doc__)
    asyncio.run(run(cmd, args, light_key))
