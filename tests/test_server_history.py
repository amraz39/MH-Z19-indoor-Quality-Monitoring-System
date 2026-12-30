import sys,unittest,gzip
from datetime import datetime,timedelta
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import pandas as pd
import numpy as np
from matplotlib.figure import Figure
from server_history import parse_server_history,merge_history,history_segments,plot_history,_get_history_text,HistoryRefresh

class ServerHistoryTest(unittest.TestCase):
 def setUp(self):
  self.base=datetime(2026,1,1,12,0,0);self.end=self.base+timedelta(minutes=10)
 def local(self,points):
  return pd.DataFrame([{'timestamp':self.base+timedelta(seconds=t),'co2':v,'temperature':22,'humidity':50,'message':m} for t,v,m in points],columns=['timestamp','co2','temperature','humidity','message'])
 def server(self,points):
  return pd.DataFrame([{'timestamp':self.base+timedelta(seconds=t),'co2':v} for t,v in points],columns=['timestamp','co2'])
 def test_fills_multiple_gaps_without_replacing_local(self):
  local=self.local([(0,600,''),(5,602,''),(180,800,''),(185,802,''),(420,900,''),(425,902,'')])
  server=self.server([(0,1000),(60,650),(120,700),(180,1100),(240,850),(300,870),(360,890),(420,1200)])
  frame=merge_history(local,server,self.base,self.end)
  self.assertEqual(frame[frame.source=='real-time'].co2.tolist(),[600,602,800,802,900,902])
  self.assertEqual(frame[frame.source=='server'].co2.tolist(),[650,700,850,870,890])
  self.assertTrue(frame[frame.source=='server'].temperature.isna().all())
 def test_real_time_takes_priority_for_the_whole_server_minute(self):
  local=self.local([(20,650,''),(59,660,''),(120,700,'')])
  frame=merge_history(local,self.server([(0,630),(60,670),(120,710),(180,720)]),self.base,self.end)
  self.assertEqual(frame[frame.source=='server'].co2.tolist(),[670,720])
  self.assertEqual(frame[frame.source=='real-time'].co2.tolist(),[650,660,700])
 def test_graph_uses_small_markers_and_no_cross_source_connector(self):
  from matplotlib.collections import LineCollection
  frame=merge_history(self.local([(0,600,''),(5,602,''),(180,800,'')]),self.server([(60,650),(120,700)]),self.base,self.end)
  ax=Figure().subplots();plot_history(ax,frame,self.base,self.end)
  live=ax.lines[0]
  self.assertLessEqual(live.get_markersize(),1.2)
  self.assertLessEqual(live.get_linewidth(),1.0)
  self.assertFalse(any(isinstance(c,LineCollection) for c in ax.collections))
 def test_known_bad_sensor_values_are_not_filled(self):
  local=self.local([(0,600,''),(60,np.nan,'[CO2_STALE]'),(180,700,'')])
  frame=merge_history(local,self.server([(60,400),(120,405)]),self.base,self.end)
  self.assertEqual(len(frame[frame.source=='server']),0)
  self.assertEqual(len(frame[frame.source=='missing']),1)
  real,server,missing=history_segments(frame,self.base,self.end)
  self.assertEqual(len(real),0);self.assertEqual(len(server),0);self.assertTrue(missing)
 def test_server_fills_generic_offline_blanks(self):
  local=self.local([(0,600,''),(60,np.nan,'[OK]'),(180,700,'')])
  frame=merge_history(local,self.server([(60,620),(120,650)]),self.base,self.end)
  self.assertEqual(frame[frame.source=='server'].co2.tolist(),[620,650])
 def test_server_only_history_renders_without_local_file_rows(self):
  frame=merge_history(self.local([]),self.server([(60,620),(120,650)]),self.base,self.end)
  self.assertEqual(frame.source.tolist(),['server','server'])
  ax=Figure().subplots();plot_history(ax,frame,self.base,self.end)
  self.assertIn('CO2 server saved [ppm]',ax.get_legend_handles_labels()[1])
  self.assertTrue(history_segments(frame,self.base,self.end)[2])
 def test_no_values_creates_missing_band_and_labels(self):
  frame=merge_history(self.local([]),self.server([]),self.base,self.end)
  ax=Figure().subplots();plot_history(ax,frame,self.base,self.end)
  labels=ax.get_legend_handles_labels()[1]
  self.assertEqual(labels,['CO2 real-time [ppm]','CO2 server saved [ppm]','CO2 missing'])
  self.assertEqual(len(history_segments(frame,self.base,self.end)[2]),1)
 def test_long_gaps_are_never_connected(self):
  frame=merge_history(self.local([(0,600,''),(600,900,'')]),self.server([]),self.base,self.end)
  real,server,missing=history_segments(frame,self.base,self.end)
  self.assertEqual(len(real),0);self.assertEqual(len(server),0);self.assertTrue(missing)
 def test_range_crops_both_sources(self):
  local=self.local([(0,600,''),(180,800,''),(420,900,'')]);server=self.server([(60,650),(240,850),(480,950)])
  frame=merge_history(local,server,self.base+timedelta(seconds=150),self.base+timedelta(seconds=300))
  self.assertEqual(frame.co2.tolist(),[800,850])
 def test_parsing_and_stale_v3_filter(self):
  def ms(t):return int((self.base+timedelta(seconds=t)).timestamp()*1000)
  text='\n'.join([f'600,{ms(0)},0',f'700,{ms(120)},0',f'800,{ms(240)},0','NaN,123,0','invalid'])
  messages=f'sensor warmup [COLD_WARMUP],{ms(120)}'
  frame=parse_server_history(text,messages,self.end)
  self.assertEqual(frame.co2.tolist(),[600,800])
 def test_duplicate_server_timestamps_and_bad_values(self):
  ts=int(self.base.timestamp()*1000)
  frame=parse_server_history(f'600,{ts},0\n601,{ts},0\nNaN,{ts},0\n6000,{ts},0',None,self.end)
  self.assertEqual(frame.co2.tolist(),[601])
 def test_range_change_requests_are_coalesced(self):
  state=HistoryRefresh()
  self.assertTrue(state.request())
  self.assertFalse(state.request())
  self.assertFalse(state.request())
  self.assertTrue(state.completed())
  self.assertTrue(state.request())
  self.assertFalse(state.completed())
 def test_no_server_data_keeps_true_gaps(self):
  frame=merge_history(self.local([(0,600,''),(600,900,'')]),self.server([]),self.base,self.end)
  ax=Figure().subplots();plot_history(ax,frame,self.base,self.end)
  self.assertIn('CO2 missing',ax.get_legend_handles_labels()[1])
  self.assertTrue(len(history_segments(frame,self.base,self.end)[2]))
 def test_gzip_and_safe_redirect(self):
  class Response:
   def __init__(self,status,body=b'',location=None):self.status_code=status;self.headers={'Location':location} if location else {};self.body=body
   def __enter__(self):return self
   def __exit__(self,*args):pass
   def iter_content(self,chunk_size):yield self.body
  class Session:
   def __init__(self,location='/history.gz'):self.calls=0;self.location=location
   def get(self,url,**kwargs):
    self.calls+=1
    return Response(301,location=self.location) if self.calls==1 else Response(200,gzip.compress(b'600,1767268800000,0\n'))
  self.assertIn('600,',_get_history_text(Session(),'sensor.example.org',9443,'token',12))
  with self.assertRaises(ValueError):_get_history_text(Session('http://sensor.example.org:9443/history.gz'),'sensor.example.org',9443,'token',12)
if __name__=='__main__':unittest.main()
