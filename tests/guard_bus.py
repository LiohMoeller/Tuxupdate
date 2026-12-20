"""Run under dbus-run-session, with a private mock system bus."""
import os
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

for phase in ('acquire','install','update'):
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

    @dbus.service.method('org.freedesktop.NetworkManager', in_signature='', out_signature='u')
    def CheckConnectivity(self):
        self.probes += 1
        if self.probes == 6:
            # Missing or denied active probe must not prevent a check.
            raise dbus.DBusException('Connectivity check unavailable')
        return dbus.UInt32(1 if self.probes == 1 else 4)

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, interface, name):
        assert (interface, name) == ('org.freedesktop.NetworkManager', 'State')
        self.queries += 1
        return dbus.UInt32(20 if self.queries in (1, 3, 4) else 70)

class Target(dbus.service.Object):
    checks = 0
    force_equal = False

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='', out_signature='s')
    def CheckNew(self):
        self.checks += 1
        if self.force_equal:
            return '20261220123456'
        if self.checks in (2, 4, 5):
            raise dbus.DBusException('Protocol error')
        if self.checks == 1:
            return '20261220123456'
        if self.checks == 6:
            return '20261220123456'  # equals the installed version injected by monitor-test
        return ''

    @dbus.service.method('org.freedesktop.sysupdate1.Target', in_signature='st', out_signature='s')
    def Describe(self, version, flags):
        return '{}'

network = Network(bus, '/org/freedesktop/NetworkManager')
target = Target(bus, '/org/freedesktop/sysupdate1/target/host')
bus.request_name('org.freedesktop.NetworkManager')
p = subprocess.Popen(['build/monitor-test', '--background-check', '--check-test'])
pump(27, lambda: p.poll() is not None)
assert p.poll() == 0, 'offline, reconnect, transient and persistent protocol errors, and fallback must work'
assert network.queries == 7 and network.probes == 6 and target.checks == 6, 'manual checks must re-probe and protocol retries must be bounded'

# An equal-version response is not an actionable update. The background
# path must return successfully before ListJobs/Acquire or any download.
before_jobs = manager.queries
target.force_equal = True
p = subprocess.Popen(['build/monitor-test', '--background-check', '--background-equal-test'])
pump(5, lambda: p.poll() is not None)
assert p.poll() == 0, 'equal installed version must be a successful no-op'
assert manager.queries == before_jobs, 'equal installed version must not start a download job'
target.force_equal = False
