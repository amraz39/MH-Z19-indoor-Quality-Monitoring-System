import sys, unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from sensor_status import co2_unavailable
from health_tooltip import health_rows
class SensorStatusTest(unittest.TestCase):
 def test_explicit_warmup_and_stale(self):
  for msg in ("[COLD_WARMUP]", "[CO2_STALE]", "[OFFSET_RECOVERY]"):
   self.assertTrue(co2_unavailable(msg))
 def test_older_or_normal_firmware(self):
  for msg in (None,"[OK_RISING]", "[DHT_STALE]", "[UART_STALE]"):
   self.assertFalse(co2_unavailable(msg))
class HealthTooltipTest(unittest.TestCase):
 def table(self, message):
  return {field:(value,meaning) for field,value,meaning in health_rows(message)}
 def test_full_status_uses_current_values_and_explains_states(self):
  rows=self.table('Air [OK] {H:NORMAL A:IDLE n:180 aq:0 ar:0 ad:-3 ae:0 hs:0 hn:2 hq:0 hg:1}')
  self.assertEqual(len(rows),11)
  self.assertEqual(rows['n'][0],'180');self.assertEqual(rows['ad'][0],'-3')
  self.assertIn('normal monitoring',rows['H'][1]);self.assertIn('not currently tracking',rows['A'][1])
  self.assertIn('quiet-period',rows['aq'][1]);self.assertIn('no reset is implied',rows['hg'][1])
 def test_all_states_are_explained(self):
  for field,states in [('H',['LEARN','LEARNING','NORMAL','SUSPECT','CONFIRMED']),('A',['LEARN','LEARNING','IDLE','WATCH','SUSPECT'])]:
   for state in states:
    self.assertNotIn('Unrecognized',self.table('{'+field+':'+state+'}')[field][1])
  self.assertIn('does not trigger a reset',self.table('{A:SUSPECT}')['A'][1])
 def test_short_unknown_and_missing_messages(self):
  rows=self.table('{H:LEARN A:IDLE}')
  self.assertEqual(rows['aq'][0],'—');self.assertIn('Not included',rows['aq'][1])
  self.assertIn('Unrecognized',self.table('{H:NEW}')['H'][1])
  self.assertEqual(health_rows('sensor initializing'),[])
  self.assertEqual(health_rows(None),[])
 def test_guards_and_environmental_uncertainty(self):
  rows=self.table('{H:SUSPECT A:WATCH ae:0 hg:0}')
  self.assertIn('may be unavailable',rows['ae'][1]);self.assertIn('prevents',rows['hg'][1])
if __name__ == '__main__': unittest.main()
