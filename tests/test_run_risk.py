import copy
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from scripts.run_risk import analyze_run, validate_costs
from scripts import server


def fixture():
    events = []
    for seq, time, position, pnl, filled in ((1, 0, 0, 0, 0), (2, 10, 2, 10, 2),
                                              (3, 30, 2, -6, 2), (4, 40, 0, -2, 4)):
        events.append({'seq': seq, 'time_ns': time, 'position': position, 'pnl_ticks': pnl,
                       'cash_ticks': pnl - position * 10000, 'reserved_buys': 0, 'reserved_sells': 0,
                       'health': 'live', 'connected': True,
                       'market': {'bids': [{'price_ticks': 9990}], 'asks': [{'price_ticks': 10010}]},
                       'orders': [{'filled': filled, 'leaves': 0, 'state': 'Filled'}]})
    events[1].update(health='recovering', reserved_buys=4)
    events[1]['orders'][0].update(state='PendingCancel', leaves=3)
    events[2]['connected'] = False
    return {'run_id': 'fixture', 'config': {'max_position': 5}, 'events': events,
            'summary': {'trace_verified': True, 'recovery_verified': True}}


class RunRiskTests(unittest.TestCase):
    def test_costs_drawdown_time_weighting_and_reservations(self):
        run = fixture()
        original = copy.deepcopy(run)
        result = analyze_run(run, {'fee_ticks': 1, 'slippage_ticks': 0.5})
        summary = result['summary']
        self.assertEqual(summary['cost_ticks'], 6)
        self.assertEqual(summary['filled_quantity'], 4)
        self.assertEqual(summary['net_pnl_ticks'], -8)
        self.assertEqual(summary['max_drawdown_ticks'], 16)
        self.assertEqual(summary['max_worst_case_exposure'], 6)
        self.assertEqual(summary['exposure_violations'], 1)
        self.assertEqual(summary['max_pending_cancel_quantity'], 3)
        self.assertEqual(summary['unhealthy_ns'], 20)
        self.assertEqual(summary['disconnected_ns'], 10)
        self.assertEqual(summary['time_weighted_abs_inventory'], 1.5)
        self.assertEqual(run, original)

    def test_signed_inventory_shocks(self):
        run = fixture()
        run['events'][-1]['position'] = -3
        result = analyze_run(run)
        plus = next(row for row in result['shocks'] if row['shock_bps'] == 100)
        self.assertEqual(plus['pnl_change_ticks'], -300)
        self.assertEqual(plus['stressed_equity_ticks'], -302)

    def test_missing_and_crossed_marks_remain_unavailable(self):
        for market in ({'bids': [], 'asks': []}, {'bids': [{'price_ticks': 10010}], 'asks': [{'price_ticks': 9990}]}):
            run = fixture()
            run['events'][-1].update(position=2, market=market)
            result = analyze_run(run)
            self.assertIsNone(result['summary']['net_pnl_ticks'])
            self.assertEqual(result['shocks'], [])

    def test_duplicate_same_time_events_do_not_double_count_cost_or_duration(self):
        run = fixture()
        run['events'].insert(2, copy.deepcopy(run['events'][1]))
        result = analyze_run(run, {'fee_ticks': 1})['summary']
        self.assertEqual(result['filled_quantity'], 4)
        self.assertEqual(result['cost_ticks'], 4)
        self.assertEqual(result['unhealthy_ns'], 20)

    def test_bounds_and_invalid_history(self):
        for costs in ({'fee_ticks': True}, {'fee_ticks': -1}, {'slippage_ticks': float('inf')}, {'fee_ticks': float('nan')}, {'fee_ticks': 101}, {'unknown': 1}):
            with self.assertRaises(ValueError):
                validate_costs(costs)
        run = fixture()
        run['events'][-1]['time_ns'] = 1
        with self.assertRaises(ValueError):
            analyze_run(run)
        run = fixture()
        run['events'][-1]['orders'][0]['filled'] = 0
        with self.assertRaises(ValueError):
            analyze_run(run)


class StudyTests(unittest.TestCase):
    def test_paired_seeds_aggregation_and_persistent_catalog(self):
        with tempfile.TemporaryDirectory() as temporary:
            state = server.LabState(Path(temporary))
            def scenario(config):
                run = fixture()
                run['config'] = config
                run['run_id'] = f"{config['seed']}-{config['strategy']}"
                return run
            with mock.patch.object(state, '_simulate', side_effect=scenario) as simulate:
                result = state.study({'config': {'seed': 2**32 - 1}, 'seed_count': 2})
            self.assertEqual(simulate.call_count, 6)
            self.assertEqual([row['seed'] for row in result['rows']], [2**32 - 1]*3 + [0]*3)
            self.assertTrue(result['summary']['all_verified'])
            self.assertEqual(len(result['aggregates']), 3)
            self.assertTrue(all(row['paired_pnl_delta_ticks'] == 0 for row in result['rows']))
            self.assertEqual(state.cached({'study'}), result)

    def test_limits_busy_and_correctness_gate(self):
        with tempfile.TemporaryDirectory() as temporary:
            state = server.LabState(Path(temporary))
            for config in ({'config': {'rounds': 25}}, {'seed_count': 4}, {'seed_count': True}, {'sweep': 'profit'}, {'arbitrary': 1}):
                with self.assertRaises(ValueError):
                    state.study(config)
            with state.job(), self.assertRaises(server.APIError):
                state.study({})
            bad = fixture()
            bad['summary']['trace_verified'] = False
            with mock.patch.object(state, '_simulate', return_value=bad), self.assertRaises(server.APIError):
                state.study({'seed_count': 1})
            self.assertEqual(state.catalog()[0]['status'], 'failed')


if __name__ == '__main__':
    unittest.main()
