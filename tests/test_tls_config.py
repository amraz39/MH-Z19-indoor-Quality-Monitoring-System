import sys, unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from tls_config import parse_tls_config, safe_redirect
class TlsConfigTest(unittest.TestCase):
 def test_valid(self):
  self.assertEqual(parse_tls_config('#define BLYNK_TLS_HOST "sensor.example.org"\n#define BLYNK_TLS_PORT 9443'),('sensor.example.org',9443))
  self.assertEqual(parse_tls_config('#define BLYNK_TLS_HOST "sensor.example.org"'),('sensor.example.org',9443))
 def test_rejects_missing_or_unsafe(self):
  for text in ('', '#define BLYNK_TLS_HOST "bad/name"', '#define BLYNK_TLS_HOST "sensor.example.org"\n#define BLYNK_TLS_PORT "0"', '#define BLYNK_TLS_HOST "sensor.example.org"\n#define BLYNK_TLS_PORT invalid'):
   with self.assertRaises(ValueError):parse_tls_config(text)
 def test_redirects_stay_on_secure_origin(self):
  base='https://sensor.example.org:9443/token/data/V12'
  self.assertEqual(safe_redirect(base,'/history.gz','sensor.example.org',9443),'https://sensor.example.org:9443/history.gz')
  for target in ('http://sensor.example.org:9443/file','https://other.example.org:9443/file','https://sensor.example.org/file','https://user@sensor.example.org:9443/file'):
   with self.assertRaises(ValueError):safe_redirect(base,target,'sensor.example.org',9443)
 def test_engineering_log_redacts_authentication_token(self):
  import ast, contextlib, io, os, tempfile
  from datetime import datetime
  source=(Path(__file__).resolve().parents[1]/'dashboard.py').read_text(encoding='utf-8')
  node=next(x for x in ast.parse(source).body if isinstance(x,ast.FunctionDef) and x.name=='log_txt')
  with tempfile.TemporaryDirectory() as d:
   path=str(Path(d)/'engineering.txt')
   env={'datetime':datetime,'os':os,'TXT_LOG_FILE':path,'AUTH_TOKEN':'example-secret-token'}
   exec(compile(ast.Module(body=[node],type_ignores=[]),'dashboard.py','exec'),env)
   output=io.StringIO()
   with contextlib.redirect_stdout(output):env['log_txt']('request failed /example-secret-token/get/V12')
   self.assertNotIn('example-secret-token',Path(path).read_text())
   self.assertNotIn('example-secret-token',output.getvalue())
   self.assertIn('[REDACTED]',Path(path).read_text())
if __name__ == '__main__': unittest.main()
