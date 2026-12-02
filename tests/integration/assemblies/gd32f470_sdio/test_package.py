"""Exact SDHC read-only admission; no alternate protocol or hidden transport."""
from pathlib import Path
import json
import tempfile
import unittest
from tools.configure import configure

FIXTURE=Path(__file__).resolve().parent
ROOT=FIXTURE.parents[3]
class ReadonlySdPackageTests(unittest.TestCase):
    def resolve(self,changes=(),reserved=(),part=None):
        board=json.loads((FIXTURE/'board/board.json').read_text())
        board['reserved_resources']+=list(reserved)
        if part:board['soc']=part
        text=(FIXTURE/'assembly.toml').read_text()
        for old,new in changes:text=text.replace(old,new)
        with tempfile.TemporaryDirectory(prefix='gd32-sdio-') as area:
            p=Path(area);(p/'board').mkdir();(p/'board/board.json').write_text(json.dumps(board))
            (p/'assembly.toml').write_text(text)
            return configure.resolve_ir(p/'assembly.toml',ROOT)
    def test_selected_one_bit_read_only_host_owns_pads_clock_and_controller(self):
        value=self.resolve()
        self.assertEqual(value.part,'GD32F470ZGT6')
        self.assertEqual([(x.kind,x.mode,x.controller) for x in value.controllers],[('block','sdio-poll','SDIO')])
        self.assertEqual({c.key for c in value.claims if c.owner=='media'}, {'pin:PC8','pin:PC12','pin:PD2','controller:SDIO','clock:ck48m'})
        self.assertFalse(value.physical_qualified)
    def test_other_widths_protocols_speeds_and_engines_never_fall_back(self):
        for old,new in [('bus_width=1','bus_width=4'),('bus_width=1','bus_width=8'),('protocol="sd-memory"','protocol="mmc"'),('protocol="sd-memory"','protocol="sdio"'),('protocol="sd-memory"','protocol="automatic"'),('speed="default"','speed="high-speed"'),('speed="default"','speed="turbo"'),('mode="sdio-poll"','mode="sdio-dma"')]:
            with self.subTest(new=new),self.assertRaises(ValueError):self.resolve([(old,new)])
    def test_numeric_limits_are_real_finite_and_positive(self):
        for old,new in [('max_blocks=1','max_blocks=33'),('poll_budget=65535','poll_budget=0'),('stop_timeout_us=1000000','stop_timeout_us=0')]:
            with self.subTest(new=new),self.assertRaises(ValueError):self.resolve([(old,new)])
    def test_socket_and_shared_ck48m_are_exclusive_resources(self):
        for resource in ['PC8','PC12','PD2','controller:SDIO','clock:ck48m']:
            with self.subTest(resource=resource),self.assertRaises(ValueError):self.resolve(reserved=[resource])
    def test_unreviewed_part_cannot_inherit_an_sd_socket(self):
        for part in ['GD32F403ZET6','GD32F470ZET6','GD32F407VET6']:
            with self.subTest(part=part),self.assertRaises(ValueError):self.resolve(part=part)
if __name__=='__main__':unittest.main()
