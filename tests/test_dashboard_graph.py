import ast,sys,tempfile,unittest
from datetime import datetime,timedelta
from pathlib import Path
from types import SimpleNamespace
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import pandas as pd
import numpy as np
import matplotlib.dates as mdates
import matplotlib.ticker as mticker
from matplotlib.figure import Figure
from matplotlib.backends.backend_agg import FigureCanvasAgg
from server_history import merge_history,plot_history
from restart_events import infer_recorded_boots,combine_markers,plot_restart_markers

class DashboardGraphIntegrationTest(unittest.TestCase):
 def test_each_range_draws_real_server_and_missing_without_writing_csv(self):
  source=(Path(__file__).resolve().parents[1]/'dashboard.py').read_text(encoding='utf-8')
  node=next(x for x in ast.parse(source).body if isinstance(x,ast.FunctionDef) and x.name=='redraw_history_graph')
  now=datetime.now().replace(microsecond=0)
  with tempfile.TemporaryDirectory() as d:
   path=Path(d)/'local.csv'
   local=pd.DataFrame([{'timestamp':now-timedelta(minutes=40),'temperature':22,'humidity':50,'co2':600,'message':'OK'},
                       {'timestamp':now-timedelta(minutes=5),'temperature':22,'humidity':50,'co2':700,'message':'OK'}])
   local.to_csv(path,index=False);before=path.read_bytes()
   server=pd.DataFrame([{'timestamp':now-timedelta(minutes=35),'co2':610}, {'timestamp':now-timedelta(minutes=34),'co2':620}])
   for hours in (1,3,24,48,168):
    fig=Figure(figsize=(8,4));canvas=FigureCanvasAgg(fig);ax=fig.subplots();logs=[]
    env={'pd':pd,'np':np,'datetime':datetime,'timedelta':timedelta,'mdates':mdates,'mticker':mticker,
         'CSV_LOG_FILE':str(path),'history_var':SimpleNamespace(get=lambda:str(hours)),
         'server_history_df':server,'graph_zoom':None,'current_df':None,'current_local_df':None,'restart_markers':[],
         'restart_hover':None,'restart_hover_id':None,'ax':ax,'figure':fig,'canvas':canvas,
         'merge_history':merge_history,'plot_history':plot_history,'CO2_MODERATE':1000,
         'restart_store':None,'combine_markers':combine_markers,'infer_recorded_boots':infer_recorded_boots,
         'plot_restart_markers':plot_restart_markers,'log_txt':logs.append}
    exec(compile(ast.Module(body=[node],type_ignores=[]),'dashboard.py','exec'),env)
    env['redraw_history_graph']()
    self.assertFalse(any('ERROR' in x for x in logs),logs)
    labels=ax.get_legend_handles_labels()[1]
    self.assertIn('CO2 real-time [ppm]',labels);self.assertIn('CO2 server saved [ppm]',labels);self.assertIn('CO2 missing',labels)
    self.assertEqual(len(env['current_df'][env['current_df'].source=='server']),2)
    self.assertAlmostEqual((ax.get_xlim()[1]-ax.get_xlim()[0])*24,hours,places=2)
   self.assertEqual(path.read_bytes(),before)
 def test_click_on_server_point_shows_source_without_inventing_environment(self):
  source=(Path(__file__).resolve().parents[1]/'dashboard.py').read_text(encoding='utf-8')
  node=next(x for x in ast.parse(source).body if isinstance(x,ast.FunctionDef) and x.name=='on_graph_click')
  when=datetime.now().replace(microsecond=0)
  frame=pd.DataFrame([{'timestamp':when,'co2':875.0,'temperature':np.nan,'humidity':np.nan,'source':'server'}])
  class Label:
   def __init__(self):self.text=''
   def configure(self,**kwargs):self.text=kwargs.get('text','')
  label=Label();env={'current_df':frame,'pd':pd,'mdates':mdates,'label_click_info':label,
                     'co2_color':lambda value:'white','log_txt':lambda value:None}
  exec(compile(ast.Module(body=[node],type_ignores=[]),'dashboard.py','exec'),env)
  env.update({'graph_zoom':None,'ax':object(),'middle_clicks':[]})
  env['on_graph_click'](SimpleNamespace(xdata=mdates.date2num(when),inaxes=env['ax'],dblclick=False,button=1))
  self.assertIn('CO2 server saved',label.text)
  self.assertIn('minute average',label.text)
  self.assertIn('Temperature/humidity unavailable',label.text)

 def test_triple_middle_click_refreshes_without_resetting_zoom(self):
  source=(Path(__file__).resolve().parents[1]/'dashboard.py').read_text(encoding='utf-8')
  node=next(x for x in ast.parse(source).body if isinstance(x,ast.FunctionDef) and x.name=='on_graph_click')
  ax=object(); calls=[]; clock=SimpleNamespace(monotonic=lambda:10.0)
  env={'ax':ax,'graph_zoom':('x','y'),'current_df':None,'middle_clicks':[],'time':clock,
       'request_server_history':lambda:calls.append('refresh'),'redraw_history_graph':lambda:calls.append('redraw')}
  exec(compile(ast.Module(body=[node],type_ignores=[]),'dashboard.py','exec'),env)
  def click(button=2,dblclick=False,where=ax,x=10,y=10):
   env['on_graph_click'](SimpleNamespace(button=button,dblclick=dblclick,inaxes=where,x=x,y=y,xdata=None))
  click();click(dblclick=True);self.assertEqual(calls,[])
  click();self.assertEqual(calls,['refresh']);self.assertEqual(env['graph_zoom'],('x','y'))
  click();click();clock.monotonic=lambda:12.0;click();self.assertEqual(calls,['refresh'])
  click(x=100);click();self.assertEqual(calls,['refresh'])
  click(button=1,dblclick=True);self.assertEqual(calls,['refresh','redraw']);self.assertIsNone(env['graph_zoom'])
  click(where=None);self.assertEqual(env['middle_clicks'],[])
 def test_mouse_wheel_zoom_and_live_redraw_state(self):
  source=(Path(__file__).resolve().parents[1]/'dashboard.py').read_text(encoding='utf-8')
  node=next(x for x in ast.parse(source).body if isinstance(x,ast.FunctionDef) and x.name=='on_graph_scroll')
  fig=Figure();canvas=FigureCanvasAgg(fig);ax=fig.subplots();ax.set_xlim(0,100);ax.set_ylim(0,100)
  env={'ax':ax,'canvas':canvas,'graph_zoom':None,'mticker':mticker}
  exec(compile(ast.Module(body=[node],type_ignores=[]),'dashboard.py','exec'),env)
  env['on_graph_scroll'](SimpleNamespace(inaxes=ax,xdata=25,ydata=50,button='up'))
  self.assertAlmostEqual(ax.get_xlim()[1]-ax.get_xlim()[0],100/1.5)
  self.assertEqual(env['graph_zoom'],(ax.get_xlim(),ax.get_ylim()))
  env['on_graph_scroll'](SimpleNamespace(inaxes=ax,xdata=25,ydata=50,button='down'))
  self.assertAlmostEqual(ax.get_xlim()[1]-ax.get_xlim()[0],100)
  old=env['graph_zoom'];env['on_graph_scroll'](SimpleNamespace(inaxes=None,xdata=None,ydata=None,button='up'))
  self.assertEqual(env['graph_zoom'],old)
 def test_history_refresh_only_startup_and_range_change(self):
  source=(Path(__file__).resolve().parents[1]/'dashboard.py').read_text(encoding='utf-8')
  self.assertIn('history_var.trace_add("write", on_history_range_changed)',source)
  self.assertIn('app.after(250, request_server_history)',source)
  tree=ast.parse(source)
  request=next(x for x in tree.body if isinstance(x,ast.FunctionDef) and x.name=='request_server_history')
  self.assertFalse(any(isinstance(x,ast.Attribute) and x.attr=='after' for x in ast.walk(request)))
if __name__=='__main__':unittest.main()
