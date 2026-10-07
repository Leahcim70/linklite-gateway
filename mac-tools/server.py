"""Local web UI for Linklite lights: pair lights and control each one.

    .venv/bin/python server.py      # then open http://localhost:8765

All lights form one mesh network, so one Bluetooth connection (to whichever
light is nearest) reaches all of them; it is kept open and re-established when
lost. Only one controller can be connected at a time: close the phone app while
this is running. State (keys, lights) lives in mesh_state.json.
"""
import asyncio
from pathlib import Path

from aiohttp import web

import mesh

HOST, PORT = "127.0.0.1", 8765


class Hub:
    """The shared network connection. Commands are serialized; the newest slider value wins."""

    def __init__(self):
        self.state = mesh.load_state(create=True)
        self.net = None
        self.lock = asyncio.Lock()
        self.pending = {}  # (address, setting) -> latest requested value
        self.scanned = {}  # BLE address -> BLEDevice from the last scan

    # --- connection
    async def _drop(self):
        if self.net is not None:
            try:
                await self.net.disconnect()
            except Exception:
                pass
        self.net = None

    async def _ensure_connected(self):
        if self.net is not None and self.net.connected:
            return
        await self._drop()
        if not self.state["lights"]:
            raise RuntimeError("No lights paired yet")
        net = mesh.MeshNetwork(self.state)
        await net.connect()
        self.net = net

    async def _run(self, action, timeout=30.0):
        """Run a command (lock must be held), reconnecting once if the connection was lost."""
        async def attempt():
            try:
                await self._ensure_connected()
                return await action(self.net)
            except Exception:
                await self._drop()
                await self._ensure_connected()
                return await action(self.net)
        try:
            return await asyncio.wait_for(attempt(), timeout)
        except asyncio.TimeoutError:
            await self._drop()
            raise RuntimeError("the light did not respond in time (is it powered, and is the phone app closed?)")

    # --- lights
    def light(self, address):
        for light in self.state["lights"]:
            if light["address"] == address:
                return light
        raise web.HTTPNotFound(text="unknown light")

    def lights(self):
        return [{"address": l["address"], "name": l["name"], "can_reset": bool(l.get("dev_key"))}
                for l in self.state["lights"]]

    async def get_state(self, address):
        self.light(address)
        async with self.lock:
            return await self._run(lambda net: net.get_state(address))

    async def set(self, address, setting, value):
        self.light(address)
        key = (address, setting)
        # While a command is in flight, later slider values replace the pending one,
        # so a fast drag ends on the final position instead of queueing every step.
        self.pending[key] = value
        async with self.lock:
            if key not in self.pending:
                return True  # a newer request already sent it
            value = self.pending.pop(key)
            if setting == "power":
                return await self._run(lambda net: net.set_onoff(address, value))
            if setting == "brightness":
                return await self._run(lambda net: net.set_brightness(address, value))
            return await self._run(lambda net: net.set_temperature(address, value))

    def rename(self, address, name):
        self.light(address)["name"] = name
        mesh.save_state(self.state)

    async def remove(self, address):
        light = self.light(address)
        reset = False
        async with self.lock:
            if light.get("dev_key"):
                try:
                    await self._run(lambda net: net.reset_node(light))
                    reset = True
                except Exception:
                    pass  # light unreachable: forget it anyway
            self.state["lights"].remove(light)
            mesh.save_state(self.state)
            if not self.state["lights"]:
                await self._drop()
        return reset

    # --- pairing
    async def scan(self):
        async with self.lock:
            found = await mesh.scan_unprovisioned(timeout=8.0)
        self.scanned = {dev.address: dev for dev, _, _ in found}
        return [{"id": dev.address, "uuid": dev_uuid, "rssi": rssi} for dev, dev_uuid, rssi in found]

    async def pair(self, device_id, name):
        device = self.scanned.get(device_id)
        if device is None:
            raise web.HTTPBadRequest(text="unknown device, scan again")
        async with self.lock:
            # Shares self.state, so sequence numbers and the new light are saved in one place.
            light, net = await mesh.pair_light(self.state, device, name=name or None, keep_connected=True)
            # Keep the pairing connection as our main one: the new light is a mesh proxy now,
            # and re-scanning right away is slow because it needs a moment to start advertising.
            await self._drop()
            self.net = net
        self.scanned.pop(device_id, None)
        return {"address": light["address"], "name": light["name"], "can_reset": True}

    async def close(self):
        await self._drop()


def int_in(body, key, lo, hi):
    try:
        value = int(body[key])
    except (KeyError, TypeError, ValueError):
        raise web.HTTPBadRequest(text=f"{key} must be a number")
    if not lo <= value <= hi:
        raise web.HTTPBadRequest(text=f"{key} must be {lo}-{hi}")
    return value


def error(e):
    return web.json_response({"error": str(e)}, status=503)


routes = web.RouteTableDef()


@routes.get("/")
async def index(request):
    return web.FileResponse(Path(__file__).with_name("ui.html"))


@routes.get("/api/lights")
async def list_lights(request):
    return web.json_response(request.app["hub"].lights())


@routes.get("/api/lights/{address:\\d+}/state")
async def light_state(request):
    try:
        return web.json_response(await request.app["hub"].get_state(int(request.match_info["address"])))
    except web.HTTPException:
        raise
    except Exception as e:
        return error(e)


@routes.post("/api/lights/{address:\\d+}/set")
async def light_set(request):
    hub, address, body = request.app["hub"], int(request.match_info["address"]), await request.json()
    if "power" in body:
        setting, value = "power", bool(body["power"])
    elif "brightness" in body:
        setting, value = "brightness", int_in(body, "brightness", 1, 100)
    elif "temperature" in body:
        setting, value = "temperature", int_in(body, "temperature", mesh.TEMP_MIN_K, mesh.TEMP_MAX_K)
    else:
        raise web.HTTPBadRequest(text="expected power, brightness or temperature")
    try:
        return web.json_response({"ok": await hub.set(address, setting, value)})
    except web.HTTPException:
        raise
    except Exception as e:
        return error(e)


@routes.post("/api/lights/{address:\\d+}/rename")
async def light_rename(request):
    name = str((await request.json()).get("name", "")).strip()
    if not name:
        raise web.HTTPBadRequest(text="name is required")
    request.app["hub"].rename(int(request.match_info["address"]), name)
    return web.json_response({"ok": True})


@routes.delete("/api/lights/{address:\\d+}")
async def light_remove(request):
    try:
        return web.json_response({"reset": await request.app["hub"].remove(int(request.match_info["address"]))})
    except web.HTTPException:
        raise
    except Exception as e:
        return error(e)


@routes.post("/api/scan")
async def scan(request):
    try:
        return web.json_response(await request.app["hub"].scan())
    except Exception as e:
        return error(e)


@routes.post("/api/pair")
async def pair(request):
    body = await request.json()
    try:
        return web.json_response(await request.app["hub"].pair(body.get("id"), str(body.get("name", "")).strip()))
    except web.HTTPException:
        raise
    except Exception as e:
        return error(e)


async def on_cleanup(app):
    await app["hub"].close()


def main():
    app = web.Application()
    app["hub"] = Hub()
    app.add_routes(routes)
    app.on_cleanup.append(on_cleanup)
    print(f"Open http://localhost:{PORT}  (Ctrl+C to stop)")
    web.run_app(app, host=HOST, port=PORT, print=None)


if __name__ == "__main__":
    main()
