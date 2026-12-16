import subprocess
import tempfile
import unittest
from pathlib import Path


class AutomaticDownloads(unittest.TestCase):
    def test_default_routes_and_metering(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "policy"
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Werror", "-x", "c++",
                            "-I", str(Path(__file__).resolve().parents[1]/"src"), "-", "-o", str(binary)],
                           check=True, text=True, input=r"""
#include "networkpolicy.h"
#include <cassert>
int main() {
    NetworkPolicy eth{false, 2};
    assert(!eth.allowed());
    eth.consider("802-3-ethernet", false, true, 4);
    assert(eth.allowed());
    eth.consider("gsm", false, false, 1);
    assert(eth.allowed());
    eth.consider("gsm", true, false, 1);
    assert(!eth.allowed());
    NetworkPolicy phone{true, 1};
    phone.consider("cdma", true, false, 1);
    assert(phone.allowed());
    phone.consider("802-11-wireless", false, true, 1);
    assert(!phone.allowed());
    for (unsigned a=0; a<=4; ++a) for (unsigned b=0; b<=4; ++b) {
        NetworkPolicy wifi{false, a};
        wifi.consider("802-11-wireless", true, false, b);
        assert(wifi.allowed() == ((a==2 || a==4) && (b==2 || b==4)));
    }
    NetworkPolicy other{true, 2};
    other.consider("vpn", true, true, 2);
    assert(!other.allowed());
}
""")
            subprocess.run([binary], check=True)
