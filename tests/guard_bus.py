"""Run under dbus-run-session, with a private mock system bus."""
import os
import json
import select
import subprocess
import time
import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

DBusGMainLoop(set_as_default=True)
os.environ['DBUS_SYSTEM_BUS_ADDRESS'] = os.environ['DBUS_SESSION_BUS_ADDRESS']
bus = dbus.SessionBus()
ctx = GLib.MainContext.default()
owner = 'ch.spacefun.Tuxupdate.gtest'
jobs = []
denied = False
unavailable = False
pipes = []

class Login(dbus.service.Object):
    @dbus.service.method('org.freedesktop.login1.Manager', in_signature='ssss', out_signature='h')
    def Inhibit(self, what, who, why, mode):
        assert (what, who, mode) == ('sleep', 'Tuxupdate', 'block')
        if denied:
            raise dbus.DBusException('Denied')
        read, write = os.pipe()
        pipes.append(read)
        fd = dbus.types.UnixFd(write)
        os.close(write)
        return fd

class Manager(dbus.service.Object):
    queries = 0

    @dbus.service.method('org.freedesktop.sysupdate1.Manager', in_signature='', out_signature='a(tsuo)')
    def ListJobs(self):
        self.queries += 1
        if unavailable:
            raise dbus.DBusException('Cannot query jobs')
        return jobs

class Notifications(dbus.service.Object):
    notices = []
    fail_next = False
    @dbus.service.method('org.freedesktop.Notifications', in_signature='susssasa{sv}i', out_signature='u',
                         async_callbacks=('reply', 'error'))
    def Notify(self, app, replaces, icon, title, body, actions, hints, timeout, reply, error):
        assert app == 'Tuxupdate'
        self.notices.append((str(title), str(body)))
        denied = self.fail_next
        self.fail_next = False
        def finish():
            if denied:
                error(dbus.DBusException('Notification unavailable'))
            else:
                reply(dbus.UInt32(len(self.notices)))
            return False
        GLib.timeout_add(150, finish)

notifications = Notifications(bus, '/org/freedesktop/Notifications')
bus.request_name('org.freedesktop.Notifications')
login = Login(bus, '/org/freedesktop/login1')
manager = Manager(bus, '/org/freedesktop/sysupdate1')
bus.request_name('org.freedesktop.login1')
bus.request_name('org.freedesktop.sysupdate1')

def pump(seconds, done=lambda: False):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline and not done():
        ctx.iteration(False)
        time.sleep(.01)

def start():
    bus.request_name(owner)
    p = subprocess.Popen(['build/tuxupdate', '--guard', owner])
    pump(5, lambda: p.poll() is not None or bus.name_has_owner(owner+'.Ready'))
    return p

for phase in ('acquire','install','update','vacuum'):
    p = start()
    assert p.poll() is None and bus.name_has_owner(owner+'.Ready')
    read = pipes.pop()
    jobs[:] = [(1, phase, 55, '/job/1')]
    bus.release_name(owner)  # caller exits or times out
    pump(1.6)
    assert not select.select([read], [], [], 0)[0]
    jobs.clear()  # success, cancellation and failure all remove the job
    pump(4, lambda: p.poll() is not None)
    assert p.poll() == 0 and os.read(read, 1) == b''
    os.close(read)
# A short outage must preserve a real job. A persistent outage after
# client exit must eventually release the logind file descriptor.
p = start()
read = pipes.pop()
unavailable = True
bus.release_name(owner)
pump(2)
assert not select.select([read], [], [], 0)[0]
jobs[:] = [(1, 'acquire', 40, '/job/1')]
unavailable = False
pump(1.5)
assert not select.select([read], [], [], 0)[0]
unavailable = True
pump(3.6)
assert not select.select([read], [], [], 0)[0]
pump(5, lambda: p.poll() is not None)
assert p.poll() == 0 and os.read(read, 1) == b''
os.close(read)
jobs.clear()
for unavailable in (True, False):
    p = subprocess.Popen(['build/monitor-test', '--background-check'])
    pump(7, lambda: p.poll() is not None)
    assert p.poll() == 0, 'unknown job must not trigger Vacuum or reboot'
denied = True
assert start().poll() == 1
assert not bus.name_has_owner(owner+'.Ready')


# Exercise the real C++ check state machine on the private bus.
class Network(dbus.service.Object):
    queries = 0
    probes = 0
    reconnect = False
    reconnect_queries = 0
    download_test = False

    @dbus.service.method('org.freedesktop.NetworkManager', in_signature='', out_signature='u')
    def CheckConnectivity(self):
        self.probes += 1
        if self.reconnect: return dbus.UInt32(1)
        if self.probes == 9:
            # Missing or denied active probe must not prevent a check.
            raise dbus.DBusException('Connectivity check unavailable')
        return dbus.UInt32(1 if self.probes == 1 else 4)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, interface, name):
        if self.download_test and (interface,name)==('org.freedesktop.NetworkManager','ActiveConnections'):
            return dbus.Array([dbus.ObjectPath('/active/wlan')],signature='o')
        assert (interface, name) == ('org.freedesktop.NetworkManager', 'State')
        self.queries += 1
        if self.reconnect:
            self.reconnect_queries += 1
            return dbus.UInt32(40 if self.reconnect_queries <= 2 else 70)
        return dbus.UInt32(20 if self.queries in (1, 3, 4) else 70)

class ActiveConnection(dbus.service.Object):
    state = 1
    route = True
    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, interface, name):
        assert interface == 'org.freedesktop.NetworkManager.Connection.Active'
        if name=='State': return dbus.UInt32(self.state)
        if name in ('Default','Default6'): return dbus.Boolean(self.route)
        if name=='Type': return '802-11-wireless'
        raise dbus.DBusException('Unknown property')

class Target(dbus.service.Object):
    checks = 0
    force_equal = False
    local_state = None
    descriptions = 0
    vacuums = 0
    recovery_mode = False
    refuse_vacuum = False
    recovery_vacuums = 0
    change_before_vacuum = False
    repeated_search = False
    reconnect = False
    reconnect_checks = 0
    repeated_checks = 0
    repeated_describes = 0
    describe_inflight = False
    overlapping_checks = 0
    notice_delay = False
    superseded = None
    superseded_checks = 0
    submissions = []

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='', out_signature='s')
    def CheckNew(self):
        self.checks += 1
        if self.reconnect:
            self.reconnect_checks += 1
            assert network.reconnect_queries >= 3, "CheckNew before network settled"
            if self.reconnect_checks <= 2: raise dbus.DBusException("Protocol error")
            return "20261220123456"
        if self.superseded is not None:
            self.superseded_checks += 1
            if self.superseded == 'denied':
                raise dbus.DBusException('Permission denied')
            if self.superseded == 'invalid': return 'bad-version'
            if self.superseded == 'backward': return '20261224220551'
            if self.superseded == 'empty': return ''
            return '20261226220551'
        if self.repeated_search:
            self.repeated_checks += 1
            if self.describe_inflight: self.overlapping_checks += 1
            if self.repeated_checks <= 2: return '20261220123456'
            if self.repeated_checks == 3: raise dbus.DBusException('Permission denied')
            return ''
        if self.recovery_mode:
            return '20261226220551' if self.change_before_vacuum or self.vacuums > self.recovery_vacuums else '20261225220551'
        if self.force_equal:
            return '20261220123456'
        if self.checks in (2, 4, 5, 6, 7, 8):
            raise dbus.DBusException('Protocol error')
        if self.checks == 1:
            return '20261220123456'
        if self.checks == 9:
            return '20261220123456'  # equals the installed version injected by monitor-test
        return ''

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='st', out_signature='sto')
    def Install(self, version, flags):
        self.submissions.append(('install', str(version)))
        raise dbus.DBusException('Unexpected install')

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='st', out_signature='sto')
    def Acquire(self, version, flags):
        self.submissions.append(('acquire', str(version)))
        raise dbus.DBusException('Unexpected acquire')

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='', out_signature='uu')
    def Vacuum(self):
        self.vacuums += 1
        if self.refuse_vacuum:
            raise dbus.DBusException('Denied')
        return (1, 0)

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='', out_signature='s')
    def GetVersion(self):
        return '20261225220551'

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='st', out_signature='s',
                         async_callbacks=('reply', 'error'))
    def Describe(self, version, flags, reply, error):
        if self.superseded is not None:
            if flags == 0:
                assert version == '20261226220551'
                reply(json.dumps(dict(changelogUrls=['https://example.invalid/newer'])))
            else:
                assert version == '20261225220551' and flags == 1
                reply(json.dumps(dict(version=version, installed=True,
                    pending=self.superseded != 'reboot', partial=False,
                    incomplete=False, obsolete=False, protected=False)))
            return
        if self.repeated_search:
            assert version == '20261220123456' and flags == 0
            self.repeated_describes += 1
            index = self.repeated_describes
            self.describe_inflight = True
            def finish():
                self.describe_inflight = False
                if index == 1:
                    reply(json.dumps(dict(changelogUrls=['https://example.invalid/new'])))
                else:
                    error(dbus.DBusException('Optional description unavailable'))
                return False
            GLib.timeout_add(250, finish)
            return
        if self.local_state is None:
            reply('{}')
            return
        assert version == '20261225220551' and flags == 1, 'reconcile offline exact version'
        self.descriptions += 1
        if self.notice_delay:
            def finish():
                reply(json.dumps(self.local_state))
                return False
            GLib.timeout_add(250, finish)
        else:
            reply(json.dumps(self.local_state))

network = Network(bus, '/org/freedesktop/NetworkManager')
target = Target(bus, '/org/freedesktop/sysupdate1/target/host')
bus.request_name('org.freedesktop.NetworkManager')
p = subprocess.Popen(['build/monitor-test', '--background-check', '--check-test'])
pump(27, lambda: p.poll() is not None)
assert p.poll() == 0, 'offline, reconnect, transient and persistent protocol errors, and fallback must work'
assert network.queries == 10 and network.probes == 9 and target.checks == 9, 'manual checks must re-probe and protocol retries must be bounded'

# Real WLAN transition: two CONNECTING observations before a route is ready,
# and two short EPROTO responses after that. All share one retry budget.
network.reconnect = target.reconnect = True
p = subprocess.Popen(['build/monitor-test', '--background-check', '--reconnect-test'])
pump(23, lambda: p.poll() is not None)
assert p.poll() == 0, 'WLAN connection transition must recover within one search'
assert network.reconnect_queries == 5 and target.reconnect_checks == 3
network.reconnect = target.reconnect = False

# An activating Wi-Fi default route must never be treated as download-ready.
# A fully activated default WLAN remains eligible; no route or deactivation
# must remain ineligible. Use the actual backend over the private D-Bus.
active_connection = ActiveConnection(bus, '/active/wlan')
network.download_test = True
for state, route, expected in ((1, True, False), (2, True, True), (2, False, False), (3, True, False)):
    active_connection.state, active_connection.route = state, route
    args = ['build/monitor-test', '--background-check', '--download-network-test']
    if expected: args.append('--expect-allowed')
    p = subprocess.Popen(args)
    pump(7, lambda: p.poll() is not None)
    assert p.poll() == 0, f'unsafe download network policy: {state=} {route=}'
network.download_test = False

# Exercise the real public refresh() entry point while Describe is delayed,
# then optional metadata failure, real CheckNew error and successful recovery.
target.repeated_search = True
p = subprocess.Popen(['build/monitor-test', '--background-check', '--repeated-search-test'])
pump(11, lambda: p.poll() is not None)
assert p.poll() == 0, 'search guard must span delayed Describe and genuine errors must stay visible'
assert (target.repeated_checks, target.repeated_describes, target.overlapping_checks) == (4, 2, 0), \
    'repeated search must never overlap the previous description'
target.repeated_search = False

# An equal-version response is not an actionable update. The background
# path must return successfully before ListJobs/Acquire or any download.
before_jobs = manager.queries
target.force_equal = True
p = subprocess.Popen(['build/monitor-test', '--background-check', '--background-equal-test'])
pump(5, lambda: p.poll() is not None)
assert p.poll() == 0, 'equal installed version must be a successful no-op'
assert manager.queries == before_jobs, 'equal installed version must not start a download job'
target.force_equal = False

# GetVersion can return a partially acquired/pending version, not a bootable
# installed image. Check the exact real C++ reconciliation against the bus.
complete = dict(version='20261225220551', installed=True, pending=False,
                partial=False, incomplete=False, obsolete=False, protected=False)
for state, active, expected in (
    (dict(complete, partial=True), [], False),
    (dict(complete, partial=True, pending=True), [], False),
    (dict(complete, pending=True), [], False),
    (dict(complete, incomplete=True), [], False),
    (dict(complete, version='different'), [], False),
    (dict(complete, partial='false'), [], False),
    ({}, [], False),
    (complete, [(1, 'vacuum', 10, '/job/1')], False),
    (complete, [(1, 'install', 10, '/job/1')], False),
    (complete, [], True),
):
    target.local_state = state
    jobs[:] = active
    before = target.descriptions
    args = ['build/monitor-test', '--background-check', '--reboot-check']
    if expected: args.append('--expect-reboot')
    p = subprocess.Popen(args)
    pump(11, lambda: p.poll() is not None)
    assert p.poll() == 0, f'unsafe reboot state {state!r} active={active!r}'
    assert target.descriptions == before + (0 if active else 1)
jobs.clear()

# Actual native completion + desktop notification bus. A visible active status
# page communicates completion without a duplicate notification; a hidden
# page (including a close while the confirmed state is still being checked)
# sends exactly once. The persisted version is only recorded after delivery
# or presentation; a denied notification may be retried. Other ready notices
# are deliberately not suppressed by this restart-only rule.
target.local_state = complete
target.notice_delay = True
for scenario, expected in (('visible', 0), ('focus-settles', 0), ('inactive', 1), ('closing', 1),
                           ('disabled', 0), ('failed-then-retry', 2)):
    notifications.notices.clear()
    notifications.fail_next = scenario == 'failed-then-retry'
    p = subprocess.Popen(['build/monitor-test', '--background-check', '--restart-notice-test', scenario])
    pump(11, lambda: p.poll() is not None)
    assert p.poll() == 0, f'restart notification lifecycle: {scenario}'
    assert len(notifications.notices) == expected, (scenario, notifications.notices)
    assert all(title == 'Restart required' for title, body in notifications.notices)
# The old observer can continue running after the window is closed. A new
# visible window must suppress its duplicate restart banner for this exact
# verified version, even with distinct per-process local settings in the test.
visible_name = 'ch.spacefun.Tuxupdate.RestartVisible.v20261225220551'
notifications.notices.clear()
peer = subprocess.Popen(['build/monitor-test', '--background-check', '--visible-restart-peer'])
try:
    pump(5, lambda: bus.name_has_owner(visible_name) or peer.poll() is not None)
    assert peer.poll() is None and bus.name_has_owner(visible_name), 'visible peer did not reconcile real state'
    p = subprocess.Popen(['build/monitor-test', '--background-check', '--restart-notice-test', 'inactive'])
    pump(11, lambda: p.poll() is not None)
    assert p.poll() == 0 and not notifications.notices, 'hidden observer emitted a redundant banner'
finally:
    peer.terminate()
    peer.wait(timeout=5)
pump(2, lambda: not bus.name_has_owner(visible_name))
assert not bus.name_has_owner(visible_name)
# A vanished peer and a different version must not swallow a real notice.
other_name = 'ch.spacefun.Tuxupdate.RestartVisible.v20261226220551'
bus.request_name(other_name)
try:
    notifications.notices.clear()
    p = subprocess.Popen(['build/monitor-test', '--background-check', '--restart-notice-test', 'inactive'])
    pump(11, lambda: p.poll() is not None)
    assert p.poll() == 0 and len(notifications.notices) == 1
finally:
    bus.release_name(other_name)
target.notice_delay = False
notifications.notices.clear()
p = subprocess.Popen(['build/monitor-test', '--background-check', '--generic-notice-test'])
pump(6, lambda: p.poll() is not None)
assert p.poll() == 0 and [n[0] for n in notifications.notices] == ['Update ready to install']

# Newer reviewed-feed candidate supersedes the acquired one. A genuine
# pending installed image still wins; invalid, empty, backwards and denied
# replies stay errors. Neither candidate may be silently installed.
for scenario in ('newer', 'reboot', 'invalid', 'backward', 'empty', 'denied'):
    target.superseded = scenario
    target.superseded_checks = 0
    target.submissions.clear()
    p = subprocess.Popen(['build/monitor-test', '--background-check',
                          '--superseded-install-test', scenario])
    pump(11, lambda: p.poll() is not None)
    assert p.poll() == 0, f'superseded install: {scenario}'
    assert not target.submissions, (scenario, target.submissions)
    assert target.superseded_checks == (2 if scenario == 'newer' else 1)
    assert not bus.name_has_owner('ch.spacefun.Tuxupdate.Submission')
target.superseded = None

# Confirm actual backend never vacuums without authoritative partial state,
# an idle native job list, and the one-shot recovery budget. Mock a changed
# candidate after Vacuum so the real client must not submit Acquire/Install.
target.recovery_mode = True
partial = dict(complete, partial=True)
for state, active, already, deny, expected_vacuums in (
    (partial, [], False, False, 1),
    (partial, [], False, True, 1),
    (partial, [], True, False, 0),
    (partial, [(1, 'acquire', 10, '/job/1')], False, False, 0),
    (partial, [(1, 'vacuum', 10, '/job/1')], False, False, 0),
    (dict(partial, protected=True), [], False, False, 0),
    (dict(partial, incomplete=True), [], False, False, 0),
    (dict(complete, partial='true'), [], False, False, 0),
    ({}, [], False, False, 0),
):
    target.local_state = state
    target.refuse_vacuum = deny
    jobs[:] = active
    before = target.vacuums
    target.recovery_vacuums = before
    args = ['build/monitor-test','--background-check','--cleanup-check']
    if already: args.append('--already-recovered')
    p = subprocess.Popen(args)
    pump(11, lambda: p.poll() is not None)
    assert p.poll() == 0, f'cleanup state {state!r}, active={active!r}, already={already}, denied={deny}'
    assert target.vacuums-before == expected_vacuums, 'unexpected Vacuum call'
jobs.clear()

# A newer feed candidate before cleanup means the previously observed partial
# is stale; do not run global Vacuum for that stale version.
target.local_state = partial
target.refuse_vacuum = False
target.change_before_vacuum = True
before = target.vacuums
target.recovery_vacuums = before
p = subprocess.Popen(['build/monitor-test','--background-check','--cleanup-check'])
pump(11, lambda: p.poll() is not None)
assert p.poll() == 0 and target.vacuums == before
