"""What the Pixel 9a's install tools share: the facts of this phone's storage, and the kernel tree's own tools.

The tools in the kernel tree (tools/backup-partitions.py, userdata-carve.py, darwin-write.py) were written for the POCO
X5 Pro: their partition lists and darwin's position are that phone's. The Pixel 9a's tools in devices/tegu/tools/ load
them and give them this phone's facts instead, so that every check and refusal they make stays the tested one.

The facts below were read from a Pixel 9a in Android (sysfs, as root, 2026-12-15; bootloader tegu-17.0-16433847): the
storage is a Samsung KLUDG4UHGC-B0E1 (the same part as the Pixel 8 this port started from), LUN 0 (sda) 249,176,064
sectors of 512 = 31,147,008 blocks of 4096; 34 partitions, userdata sda34 the last, from sector 19,599,152 (LBA 2449894,
the Pixel 8's too) for 229,576,872 sectors, to LBA 31147002, the last usable one. HakiOS's own U-Boot reads LUN 0 and
its GPT on the Pixel 9a (2026-12-15) and writes only inside darwin's data part: carve.py checks the real table against
these before it does anything.
"""
import importlib.util
import os
import sys

BS = 4096
LUN0_BLOCKS = 31147008
GPT_ENTRIES = 34
GPT_ENTRIES_LBA = 2
GPT_FIRST_USABLE = 6
GPT_LAST_USABLE = 31147002
USERDATA_ENTRY = 34                     # sda34
USERDATA_FIRST = 2449894
DARWIN_ENTRY = 35                       # sda35, the first free entry once the table is made longer
GPT_ENTRIES_AFTER = 64                  # the table made longer: 64 entries, LBA 2..3 (darwin-write.py reads LBA 1..3)
UFS_HOST = '13200000.ufs'               # sysfs: /sys/class/block/sda/device leads through the UFS controller's node


def tree():
    """The kernel tree these tools run in: the first directory up from here (as called, not resolved: devices/tegu is
    a link into the tree) that has tools/userdata-carve.py, or $HAKIOS_TREE."""
    d = os.path.dirname(os.path.abspath(sys.argv[0] if sys.argv and sys.argv[0] else __file__))
    for _ in range(6):
        if os.path.isfile(os.path.join(d, 'tools', 'userdata-carve.py')) and os.path.isdir(os.path.join(d, 'devices')):
            return d
        d = os.path.dirname(d)
    t = os.environ.get('HAKIOS_TREE')
    if t and os.path.isfile(os.path.join(t, 'tools', 'userdata-carve.py')):
        return t
    sys.exit('the kernel tree was not found: run this as devices/tegu/tools/... from it, or set HAKIOS_TREE')


def upstream(name):
    """The kernel tree's tools/NAME.py, loaded as a module (nothing runs: each has a __main__ guard)."""
    path = os.path.join(tree(), 'tools', name + '.py')
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod
