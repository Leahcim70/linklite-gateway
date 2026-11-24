"""Render the deployed three-band package; HA's configuration check is also required."""
import ast
import json
import re
from pathlib import Path
import yaml
from jinja2.nativetypes import NativeEnvironment

class Loader(yaml.SafeLoader):
    pass
Loader.add_constructor('!secret', lambda loader, node: 'TEST_SECRET')
package = yaml.load((Path(__file__).resolve().parents[2] / 'homeassistant/linklite.yaml').read_text(), Loader=Loader)
env = NativeEnvironment()
env.filters['to_json'] = json.dumps
env.tests['match'] = lambda value, pattern: re.match(pattern, str(value)) is not None
state = {
    'sensor.megalight_band_status': ('on', {'rgb': {'r': 128, 'g': 0, 'b': 0}}),
    'sensor.megalight_band_2_status': ('off', {'rgb': {'r': 0, 'g': 64, 'b': 32}}),
    'sensor.megalight_band_letzte_farbe': ('255,0,0', {'level': 128}),
    'sensor.megalight_band_2_letzte_farbe': ('0,255,128', {'level': 64}),
    'binary_sensor.megalight_band_erreichbar': ('on', {}),
    'binary_sensor.megalight_band_2_erreichbar': ('on', {}),
    'sensor.megalight_band_3_status': ('off', {'rgb': {'r': 0, 'g': 64, 'b': 32}}),
    'sensor.megalight_band_3_letzte_farbe': ('0,255,128', {'level': 64}),
    'binary_sensor.megalight_band_3_erreichbar': ('on', {}),
}
env.globals.update(states=lambda e: state[e][0], is_state=lambda e,s: state[e][0] == s,
                   state_attr=lambda e,a: state[e][1].get(a))

def render(text, **values):
    if not isinstance(text, str): return text
    value = env.from_string(text).render(**values)
    if isinstance(value, str):
        try: return ast.literal_eval(value.strip())
        except (ValueError, SyntaxError): return value.strip()
    return value

script = package['script']['megalight_band_befehl']
def command(**values):
    for step in script['sequence']:
        if 'variables' in step:
            for name, template in step['variables'].items():
                values[name] = render(template, **values)
        elif 'action' in step:
            break
    return values

assert script['mode'] == 'queued'
assert command(cmd='on')['body'] == {'light':1,'on':True} # existing callers
lights = [entry['light'][0] for entry in package['template'] if 'light' in entry]
assert len(lights) == 3
for number, light in enumerate(lights,1):
    assert render(light['level']) == (128 if number == 1 else 64)
    assert render(light['rgb']) == ([255,0,0] if number == 1 else [0,255,128])
    assert render(light['availability']) is True
    for action, cmd in [('turn_on','on'),('turn_off','off'),('set_rgb','rgb'),('set_level','level')]:
        assert light[action]['action'] == 'script.megalight_band_befehl'
        assert light[action]['data'].get('light',1) == number
        assert light[action]['data']['cmd'] == cmd
    assert command(light=number,cmd='off')['body'] == {'light':number,'on':False}
    for brightness in (1,64,128,255):
        c=command(light=number,cmd='rgb',rgb=[0,0,255],brightness=brightness)
        assert c['body'] == {'light':number,'r':0,'g':0,'b':brightness}
        assert c['need_power_on'] is (number != 1)
    c=command(light=number,cmd='level',brightness=128)
    assert c['body'] == ({'light':1,'r':128,'g':0,'b':0} if number == 1 else {'light':number,'r':0,'g':128,'b':64})
    c=command(light=number,cmd='rgb',rgb=[0,0,255])
    assert c['body']['b'] == (128 if number==1 else 64) # preserve each band's brightness
    assert command(light=number,cmd='level',brightness=0)['body'] == {'light':number,'on':False}
    status=c['status_entity']; memory=c['memory_entity']
    state[status]=('unavailable', {'rgb':None})
    state['binary_sensor.' + status.removeprefix('sensor.').replace('_status','_erreichbar')]=('off',{})
    assert render(light['availability']) is False
    c=command(light=number,cmd='level',brightness=128)
    assert c['body']['light']==number and c['src_rgb']==list(map(int,state[memory][0].split(',')))
assert [s['resource'] for s in package['sensor']] == [f'http://192.168.1.50/api/state?light={n}' for n in (1,2,3)]
assert package['rest_command']['megalight_band_api']['headers']['X-Linklite']=='1'
group = package['light'][0]
assert group['platform'] == 'group'
assert group['entities'] == [l['default_entity_id'] for l in lights]
hue = package['emulated_hue']
assert hue['listen_port'] == 80 and hue['expose_by_default'] is False
assert list(hue['entities']) == ['light.megalight_alle_bander'] and hue['entities']['light.megalight_alle_bander']['name'] == 'Lichtband'
print('PASS: all bands route independently; power, RGB, brightness, zero/off, memory and shared queue')
