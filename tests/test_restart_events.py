import ast, sys, tempfile, unittest
from datetime import datetime, timedelta
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from restart_events import (parse_journal, RestartStore, nearest_marker,
                            plot_restart_markers, infer_recorded_boots, combine_markers, event_explanation, previous_observation,
                            parse_watchdog_trace, WatchdogTraceStore, WATCHDOG_STAGES)

class RestartEventsTest(unittest.TestCase):
    def test_parser(self):
        result = parse_journal('RJ1,1234abcd,2,R|aabbccdd,20,1800000000|11223344,30,0')
        self.assertEqual(result['network_losses'], 2)
        self.assertEqual([x['code'] for x in result['events']], [20, 30])
        self.assertIsNone(parse_journal('RJ1,1234abcd,0,R|aabbccdd,999,1'))
        self.assertIsNone(parse_journal('RJ1,1234abcd,0,R|aabbccdd,20,1800000000|aabbccdd,21,1800000000'))
        self.assertIsNone(parse_journal('RJ1,1234abcd,0,R|aabbccdd,20,42'))
        self.assertEqual(parse_journal('RJ1,1234abcd,0,R|aabbccdd,102,1800000000')['events'][0]['code'],102)

    def test_same_id_confirmation_is_one_marker_and_persists(self):
        with tempfile.TemporaryDirectory() as d:
            path=str(Path(d)/'events.csv');store=RestartStore(path)
            now=datetime.fromtimestamp(1800000000)
            store.ingest([{'id':'1234abcd','code':20,'epoch':1800000000}],now)
            store.ingest([{'id':'1234abcd','code':21,'epoch':1800000000}],now)
            store.ingest([{'id':'1234abcd','code':21,'epoch':1800000000}],now)
            store.ingest([{'id':'1234abcd','code':20,'epoch':1800000000}],now)
            reloaded=RestartStore(path)
            self.assertEqual(len(reloaded.events),1)
            self.assertEqual(reloaded.events['1234abcd']['code'],21)
            self.assertEqual(len(reloaded.visible(now-timedelta(seconds=1),now+timedelta(seconds=1))),1)
            self.assertEqual(len(Path(path).read_text().splitlines()),3)
            from matplotlib.figure import Figure
            ax=Figure().subplots()
            plot_restart_markers(ax,reloaded.visible(now-timedelta(seconds=1),now+timedelta(seconds=1)))
            self.assertEqual(len(ax.lines),1)
            self.assertEqual(ax.lines[0].get_label(),'ESP8266 restart')

    def test_unknown_time_and_inhibited_are_not_plotted(self):
        with tempfile.TemporaryDirectory() as d:
            store=RestartStore(str(Path(d)/'events.csv'));now=datetime.now()
            store.ingest([{'id':'11111111','code':2,'epoch':0},
                          {'id':'22222222','code':22,'epoch':int(now.timestamp())}],now)
            self.assertEqual(store.visible(now-timedelta(days=1),now+timedelta(days=1)),[])
            store.ingest([{'id':'11111111','code':2,'epoch':int(now.timestamp())}],now)
            self.assertEqual(len(store.visible(now-timedelta(days=1),now+timedelta(days=1))),1)
            store.prune(now+timedelta(days=8));self.assertEqual(store.events,{})

    def test_watchdog_explanation_and_previous_context(self):
        import pandas as pd
        t=datetime(2026,12,27,18,57,5)
        self.assertIn('underlying cause are unknown', event_explanation({'code':1}))
        self.assertIn('not a CO2 health-detector', event_explanation({'code':1}))
        frame=pd.DataFrame({'timestamp':pd.to_datetime([t-timedelta(seconds=5),t+timedelta(seconds=1)]),
                            'co2':[864.6,400], 'message':['H:NORMAL A:IDLE','startup']})
        value=previous_observation(frame,t)
        self.assertIn('864.6 ppm',value)
        self.assertIn('H:NORMAL A:IDLE',value)
        self.assertIn('may be cached',value)
        self.assertIsNone(previous_observation(frame,t+timedelta(minutes=1)))

    def test_trace_requires_matching_watchdog_boot_and_persists(self):
        journal=parse_journal('RJ1,1234abcd,0,R|1234abcd,1,1800000000')
        self.assertEqual(parse_watchdog_trace('WD1,1234abcd,5',journal),('1234abcd',5))
        self.assertIsNone(parse_watchdog_trace('WD1,1234abce,5',journal))
        self.assertIsNone(parse_watchdog_trace('WD1,1234abcd,0',journal))
        other=parse_journal('RJ1,1234abcd,0,R|1234abcd,6,1800000000')
        self.assertIsNone(parse_watchdog_trace('WD1,1234abcd,5',other))
        with tempfile.TemporaryDirectory() as d:
            path=str(Path(d)/'trace.csv'); store=WatchdogTraceStore(path)
            self.assertTrue(store.ingest(('1234abcd',5)))
            self.assertFalse(store.ingest(('1234abcd',5)))
            self.assertEqual(WatchdogTraceStore(path).stages['1234abcd'],5)

    def test_hover_selects_nearest_only_inside_tolerance(self):
        self.assertEqual(nearest_marker([(100, 'a'),(110, 'b')], 108), 'b')
        self.assertIsNone(nearest_marker([(100, 'a')], 120))
        self.assertIsNone(nearest_marker([], 0))

    def test_dashboard_hover_shows_reason_and_hides_when_far(self):
        from types import SimpleNamespace
        from matplotlib.figure import Figure
        from matplotlib.backends.backend_agg import FigureCanvasAgg
        import matplotlib.dates as mdates
        import numpy as np
        import pandas as pd
        source=(Path(__file__).resolve().parents[1]/'dashboard.py').read_text(encoding='utf-8')
        tree=ast.parse(source)
        func=next(node for node in tree.body if isinstance(node,ast.FunctionDef) and node.name=='on_restart_hover')
        fig=Figure();canvas=FigureCanvasAgg(fig);ax=fig.subplots()
        when=datetime(2026,12,23,17,41);ax.set_xlim(mdates.date2num(when)-0.01,mdates.date2num(when)+0.01)
        hover=ax.annotate('',xy=(0,0));hover.set_visible(False)
        env={'ax':ax,'canvas':canvas,'restart_hover':hover,'restart_hover_id':None,
             'restart_markers':[(when,{'id':'1234abcd','code':21})],
             'mdates':mdates,'nearest_marker':nearest_marker,'timedelta':timedelta,
             'np':np,'current_df':pd.DataFrame({'timestamp':pd.to_datetime([when]),'co2':[1234.5]})}
        from restart_events import event_description
        env['event_description']=event_description
        env['event_explanation']=event_explanation
        env['previous_observation']=previous_observation
        env['watchdog_trace_store']=SimpleNamespace(stages={'1234abcd':5})
        env['WATCHDOG_STAGES']=WATCHDOG_STAGES
        exec(compile(ast.Module(body=[func],type_ignores=[]),'dashboard.py','exec'),env)
        x=ax.transData.transform((mdates.date2num(when),0.5))[0]
        env['on_restart_hover'](SimpleNamespace(inaxes=ax,x=x,ydata=0.5))
        self.assertTrue(hover.get_visible())
        self.assertIn('confirmed',hover.get_text())
        self.assertIn('1234.5 ppm',hover.get_text())
        self.assertIn('CO2 PWM read',hover.get_text())
        self.assertIn('not proof of cause',hover.get_text())
        env['on_restart_hover'](SimpleNamespace(inaxes=None,x=0,ydata=None))
        self.assertFalse(hover.get_visible())

    def test_inferred_boot_requires_a_nearby_transition_and_deduplicates(self):
        import pandas as pd
        t=datetime(2026,12,23,17,41)
        df=pd.DataFrame({'timestamp':pd.to_datetime([t,t+timedelta(seconds=5),t+timedelta(seconds=10),t+timedelta(seconds=15),t+timedelta(minutes=5),t+timedelta(minutes=6)]),
                         'message':['[OK]', '--> Initializacia senzora <--','[OK]','--> Initializacia senzora <--','[OK]','--> Initializacia senzora <--']})
        inferred=infer_recorded_boots(df)
        self.assertEqual(len(inferred),1)
        self.assertEqual(inferred[0][1]['code'],250)
        journal=[(t,{'id':'1234abcd','code':21,'epoch':int(t.timestamp())})]
        self.assertEqual(len(combine_markers(journal,inferred)),1)
        self.assertEqual(len(combine_markers([],inferred)),1)

if __name__ == '__main__': unittest.main()
