#!/usr/bin/env python3
"""Run in the pinned ESPHome Docker image; no Wi-Fi secrets or device required.

Loads production rotation actions and recovery worker IDs into ESPHome's host
platform. Only hardware endpoints are faked, so cancellation/reentrancy runs
through the real Script, Select, Switch, Action and Scheduler implementations.
"""
from pathlib import Path
import re
import subprocess
import sys
from string import Template
import yaml

ROOT = Path(__file__).resolve().parent.parent
CACHE = ROOT / '.esphome' / 'automation-runtime'


def check_ee03_boot():
    from esphome.components.packages import resolve_packages
    from esphome.core import CORE
    from esphome.yaml_util import load_yaml

    # A mapping in the player replaces the shared on_boot list before
    # validation. The result compiles, but the player waits forever.
    CORE.config_path = ROOT / 'builds/seeed-ee03.factory.yaml'
    config = resolve_packages(load_yaml(CORE.config_path))
    panel = next(display for display in config['display'] if display.get('id') == 'frame_panel')
    if panel.get('transform') != {'mirror_x': True, 'mirror_y': False}:
        raise AssertionError('EE03 panel requires horizontal correction for photos and setup text')
    key = next(sensor for sensor in config['binary_sensor'] if sensor.get('id') == 'ee03_button_1')
    next_photo = next(button for button in config['button'] if button.get('name') == 'Next Photo')
    if (key['pin'] != {'number': 'GPIO2', 'mode': 'INPUT_PULLUP', 'inverted': True}
            or key['trigger_on_initial_state'] or key['on_press'] != [{'button.press': next_photo['id']}]):
        raise AssertionError('EE03 BUTTON1 must trigger Next Photo only on a press')
    previews = {image['id']: image for image in config['remote_image']}
    for name, size in [('incoming_image', '1872x1404'), ('ee03_companion', '936x1404')]:
        image = previews[name]
        resize = Template(image['resize']).substitute(config['substitutions'])
        if image['type'] != 'GRAYSCALE' or not image['white_fit_margins'] or resize != size:
            raise AssertionError(f'Unexpected EE03 preview buffer for {name}')
    hooks = config['esphome']['on_boot']
    if not isinstance(hooks, list):
        raise AssertionError('EE03 boot hooks must merge as a list')
    # The controller can accept an entire frame without changing any pixels
    # if the waveform temperature was never set during initialization.
    if not any('id(frame_panel).set_force_temperature(' in action.get('lambda', '')
               for hook in hooks if hook['priority'] > 800 for action in hook['then']):
        raise AssertionError('Set the EE03 waveform temperature before display setup')
    actions = [action for hook in hooks for action in hook['then']]
    ready = 'id(immich_filter_boot_restore_complete)'
    if not any(f'{ready} = true;' in action.get('lambda', '') for action in actions):
        raise AssertionError('EE03 boot must restore filters and unblock playback')
    if not any(ready in action.get('wait_until', {}).get('condition', {}).get('lambda', '') for action in actions):
        raise AssertionError('EE03 player must wait for the shared filter restore')


def main():
    check_ee03_boot()
    rotation = yaml.safe_load((ROOT / 'common/addon/screen_rotation.yaml').read_text())
    slideshow = (ROOT / 'common/addon/immich_slideshow.yaml').read_text()
    developer = yaml.safe_load((ROOT / 'common/addon/developer_features.yaml').read_text())
    pairing_start = slideshow.index('  - platform: template\n    name: "Photos: Portrait Pairing"')
    pairing_end = slideshow.index('  - platform: template', pairing_start + 1)
    pairing_switch = yaml.safe_load(slideshow[pairing_start:pairing_end])[0]
    developer_switch = developer['switch'][0]
    for switch in (developer_switch, pairing_switch):
        switch.pop('web_server')
        switch['restore_mode'] = 'ALWAYS_OFF'
    developer['globals'][0]['restore_value'] = False
    boot_actions = developer['esphome']['on_boot'] + rotation['esphome']['on_boot']

    recovery = slideshow.split('stop_slideshow_workers(', 1)[1].split(');', 1)[0]
    workers = re.findall(r'id\((\w+)\)', recovery)
    if len(workers) != 25 or len(set(workers)) != 25:
        raise ValueError('Review the recovery fixture when its worker set changes')
    select = rotation['select'][0]
    select.pop('web_server')
    select['restore_value'] = False  # Tests must not depend on host preferences.
    globals_ = developer['globals'] + [
        {'id': 'espframe_core', 'type': 'AutomationTestCore'},
        {'id': 'frame_lvgl', 'type': 'AutomationTestDisplay *', 'initial_value': 'new AutomationTestDisplay()'},
        {'id': 'test_state', 'type': 'AutomationTestState'},
    ] + [{'id': name, 'type': 'int', 'initial_value': '0'} for name in
         ('layout_count', 'worker_count', 'fetch_count')]
    scripts = rotation['script'] + [
        {'id': 'immich_reapply_current_image_layout', 'then': [{'lambda': 'id(layout_count)++;'}]},
        {'id': 'fetch_guard', 'mode': 'single', 'then': [
            {'lambda': '''
              auto decision = esphome::espframe::slot_fetch_decision(id(test_state), true, true,
                                                                   true, false, false);
              if (decision != esphome::espframe::SlotFetchDecision::ALLOW) id(fetch_guard).stop();
            '''},
            {'lambda': 'id(fetch_count)++;'},
        ]},
    ] + [{'id': name, 'mode': 'restart', 'then': [
        {'delay': '100ms'}, {'lambda': 'id(worker_count)++;'},
    ]} for name in workers]
    actions = [{'delay': '300ms'}, {'lambda': '''
      automation_require(!id(portrait_pairing_enabled).state, "boot preserves pairing OFF");
      id(portrait_pairing_enabled).turn_on();
      id(fetch_guard).execute();
      automation_require(id(fetch_count) == 0 && !id(fetch_guard).is_running(), "self-stop suppressed continuation");
      id(developer_features_enabled).turn_on();
      id(layout_count) = 0;
      id(screen_rotation_select).publish_state("180");
    '''}, {'delay': '50ms'}, {'lambda': 'id(screen_rotation_select).publish_state("0");'},
        {'delay': '60ms'}, {'lambda': 'automation_require(id(layout_count) == 0, "restart cancelled old delay");'},
        {'delay': '100ms'}, {'lambda': 'automation_require(id(layout_count) == 1, "one delayed layout after restart");'}]
    for option, angle, pairing in [('90', 180, False), ('180', 270, False), ('270', 0, False), ('0', 90, False)]:
        actions += [{'lambda': f'id(screen_rotation_select).publish_state("{option}");'}, {'delay': '150ms'},
                    {'lambda': f'automation_require(id(frame_lvgl)->rotation == {angle} && id(portrait_pairing_enabled).state == {str(pairing).lower()}, "rotation {option} mapping/pairing");'}]
    actions += [{'lambda': '''
      id(screen_rotation_select).publish_state("90");
      id(portrait_pairing_enabled).turn_on();
      automation_require(!id(portrait_pairing_enabled).state, "direct pairing write is blocked in portrait");
      id(layout_count) = 0;
      id(developer_features_enabled).turn_off();
    '''}, {'delay': '200ms'}, {'lambda': '''
      automation_require(id(screen_rotation_select).current_option() == "0", "developer off applies firmware clamp");
      automation_require(id(frame_lvgl)->rotation == 90 && !id(portrait_pairing_enabled).state, "developer clamp preserves pairing OFF");
      automation_require(id(layout_count) == 1, "one delayed layout after reentrant clamp");
      id(portrait_pairing_enabled).turn_on();
      automation_require(id(portrait_pairing_enabled).state, "direct pairing write succeeds in landscape");
    '''}]
    start = '\n'.join(f'id({worker}).execute();' for worker in workers)
    stopped = ' && '.join(f'!id({worker}).is_running()' for worker in workers)
    actions += [{'lambda': start + '\nesphome::espframe::stop_scripts_in_order(' + recovery + ');\n'
                 + f'automation_require({stopped}, "all recovery workers stopped");'},
                {'delay': '150ms'}, {'lambda': '''
      automation_require(id(worker_count) == 0, "no late recovery continuations");
      std::puts("Automation runtime tests passed");
      std::exit(0);
    '''}]
    config = {
        'substitutions': {'screen_rotation': '0', 'screen_rotation_0': '90', 'screen_rotation_90': '180',
                          'screen_rotation_180': '270', 'screen_rotation_270': '0'},
        'esphome': {'name': 'automation-runtime-test',
                    'build_flags': [f'-include {ROOT / "tests/automation_runtime_fixture.h"}'],
                    'on_boot': boot_actions + [{'priority': -200, 'then': actions}]},
        'host': {}, 'logger': {'level': 'INFO'}, 'globals': globals_, 'select': [select],
        'switch': [developer_switch, pairing_switch],
        'script': scripts,
    }
    CACHE.mkdir(parents=True, exist_ok=True)
    config_path = CACHE / 'runtime.yaml'
    config_path.write_text(yaml.safe_dump(config, sort_keys=False))
    subprocess.run([sys.executable, '-m', 'esphome', 'compile', str(config_path)], check=True)
    executable = CACHE / '.esphome/build/automation-runtime-test/.pioenvs/automation-runtime-test/program'
    subprocess.run([str(executable)], check=True, timeout=15, cwd=CACHE)


if __name__ == '__main__':
    main()
