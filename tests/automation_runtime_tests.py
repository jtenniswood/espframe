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
import yaml

ROOT = Path(__file__).resolve().parent.parent
CACHE = ROOT / '.esphome' / 'automation-runtime'


def main():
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
    # Exercise the real hourly decision and switch actions with a delayed
    # network lease. Only the Wi-Fi condition and HTTP request are simulated.
    firmware = yaml.safe_load((ROOT / 'common/addon/firmware_update.yaml').read_text())
    auto = firmware['switch'][0]
    auto.pop('web_server')
    auto['restore_mode'] = 'ALWAYS_OFF'
    frequency = firmware['select'][0]
    frequency.pop('web_server')
    frequency['restore_value'] = False
    globals_ += [g for g in firmware['globals'] if g['id'] in ('manual_check_only', 'update_check_counter')]
    globals_ += [{'id': 'online', 'type': 'bool', 'initial_value': 'false'},
                 {'id': 'checks', 'type': 'int', 'initial_value': '0'}]
    check = next(s for s in firmware['script'] if s['id'] == 'firmware_check_when_online')
    for action in check['then']:
        if 'delay' in action:
            action['delay'] = '50ms'
        if action.get('wait_until') == {'wifi.connected': None}:
            action['wait_until'] = {'lambda': 'return id(online);'}
        if 'if' in action:
            assert action['if']['then'] == [{'update.check': 'firmware_update'}]
            action['if']['then'] = [{'lambda': 'id(checks)++;'}]
    scripts.append(check)
    # Keep the production state callback and install conditions. The host
    # fixture publishes only AVAILABLE and counts installs instead of flashing.
    globals_.append({'id': 'firmware_update', 'type': 'AutomationTestUpdate'})
    boot_actions.append(firmware['esphome']['on_boot'][0])
    install = next(s for s in firmware['script'] if s['id'] == 'firmware_auto_install_available_update')
    decision = install['then'][0]['if']
    decision['condition']['and'].remove({'update.is_available': 'firmware_update'})
    assert decision['then'][-1] == {'update.perform': 'firmware_update'}
    decision['then'] = [{'lambda': 'id(firmware_update).installs++;'}]
    scripts.append(install)
    tick = firmware['interval'][0]['then']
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
    actions += [{'switch.turn_on': 'auto_update_switch'}, *tick, {'delay': '150ms'},
                {'lambda': '''
      automation_require(id(checks) == 0, "no update check before DHCP");
      id(online) = true;
    '''}, {'delay': '150ms'}, *tick, {'delay': '150ms'}, {'lambda': '''
      automation_require(id(checks) == 1, "one check on connection, daily cadence preserved");
      id(online) = false;
      id(update_check_counter) = 24;
    '''}, *tick, {'delay': '150ms'}, {'lambda': '''
      automation_require(id(firmware_check_when_online).is_running(), "daily check waits offline");
      id(auto_update_switch).turn_off();
      automation_require(!id(firmware_check_when_online).is_running(), "disabling cancels queued check");
      id(online) = true;
      id(manual_check_only) = true;
      id(auto_update_switch).turn_on();
    '''}, {'delay': '150ms'}, {'lambda': '''
      automation_require(id(checks) == 1, "manual check remains check-only");
      auto &update = id(firmware_update);
      update.publish_available(false);
      automation_require(update.installs == 0, "manual check does not install");
      id(manual_check_only) = false;
      update.publish_available(false);
      automation_require(update.installs == 1, "new release starts one automatic install");
      update.publish_available(true);
      automation_require(update.installs == 1, "OTA error does not immediately retry");
      update.publish_available(false);
      automation_require(update.installs == 2, "fresh check can retry the same release");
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
        'host': {}, 'logger': {'level': 'INFO'}, 'globals': globals_, 'select': [select, frequency],
        'switch': [developer_switch, pairing_switch, auto],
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
