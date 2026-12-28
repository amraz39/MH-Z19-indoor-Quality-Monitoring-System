import sys, unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from sensor_status import co2_unavailable
class SensorStatusTest(unittest.TestCase):
 def test_explicit_warmup_and_stale(self):
  for msg in ("[COLD_WARMUP]", "[CO2_STALE]", "[OFFSET_RECOVERY]"):
   self.assertTrue(co2_unavailable(msg))
 def test_older_or_normal_firmware(self):
  for msg in (None,"[OK_RISING]", "[DHT_STALE]", "[UART_STALE]"):
   self.assertFalse(co2_unavailable(msg))
if __name__ == '__main__': unittest.main()
