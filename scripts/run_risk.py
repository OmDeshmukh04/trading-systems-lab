"""Account-path diagnostics and explicit fixed-inventory sensitivities."""

import math


def validate_costs(value):
    if not isinstance(value, dict) or set(value) - {'fee_ticks', 'slippage_ticks'}:
        raise ValueError('risk config accepts only fee_ticks and slippage_ticks')
    config = {'fee_ticks': 0.0, 'slippage_ticks': 0.0} | value
    for key, number in config.items():
        if type(number) not in (int, float) or not math.isfinite(number) or not 0 <= number <= 100:
            raise ValueError(f'{key} must be finite in [0, 100] ticks per executed unit')
    return config


def analyze_run(run, costs=None):
    costs = validate_costs({} if costs is None else costs)
    events = run['events']
    if not events:
        raise ValueError('run has no account events')
    unit_cost = costs['fee_ticks'] + costs['slippage_ticks']
    limit = run['config']['max_position']
    peak = max_drawdown = max_exposure = max_inventory = max_pending = 0
    unhealthy_ns = disconnected_ns = exposure_integral = 0
    violations = 0
    trace = []
    previous_time = events[0]['time_ns']
    previous = None
    previous_filled = 0
    for event in events:
        time = event['time_ns']
        if time < previous_time:
            raise ValueError('run time must not decrease')
        if previous is not None:
            duration = time - previous_time
            unhealthy_ns += duration if previous['health'] != 'live' else 0
            disconnected_ns += duration if not previous['connected'] else 0
            exposure_integral += duration * abs(previous['position'])
        filled = sum(order['filled'] for order in event['orders'])
        if filled < previous_filled:
            raise ValueError('cumulative filled quantity must not decrease')
        position = event['position']
        potential_long = position + event['reserved_buys']
        potential_short = position - event['reserved_sells']
        exposure = max(abs(potential_long), abs(potential_short))
        max_exposure = max(max_exposure, exposure)
        max_inventory = max(max_inventory, abs(position))
        violations += int(potential_long > limit or potential_short < -limit)
        pending = sum(order['leaves'] for order in event['orders'] if order['state'] == 'PendingCancel')
        max_pending = max(max_pending, pending)
        # No invented zero-price mark when an open position has no two-sided book.
        market = event['market']
        valid_mark = (bool(market['bids']) and bool(market['asks']) and
                      max(x['price_ticks'] for x in market['bids']) < min(x['price_ticks'] for x in market['asks']))
        equity = event['pnl_ticks'] - filled * unit_cost if valid_mark or position == 0 else None
        drawdown = None
        if equity is not None:
            peak = max(peak, equity)
            drawdown = peak - equity
            max_drawdown = max(max_drawdown, drawdown)
        trace.append({'seq': event['seq'], 'time_ns': time, 'position': position,
                      'equity_ticks': equity, 'drawdown_ticks': drawdown,
                      'potential_long': potential_long, 'potential_short': potential_short,
                      'filled_quantity': filled, 'health': event['health']})
        previous_time, previous, previous_filled = time, event, filled
    final = events[-1]
    duration = final['time_ns'] - events[0]['time_ns']
    bids, asks = final['market']['bids'], final['market']['asks']
    mark = (max(x['price_ticks'] for x in bids) + min(x['price_ticks'] for x in asks)) // 2 if bids and asks else 0
    mark_valid = bool(bids and asks and max(x['price_ticks'] for x in bids) < min(x['price_ticks'] for x in asks))
    net_equity = trace[-1]['equity_ticks']
    shocks = []
    if mark_valid and net_equity is not None:
        for bps in (-500, -100, -50, 0, 50, 100, 500):
            change = final['position'] * mark * bps / 10000
            shocks.append({'shock_bps': bps, 'pnl_change_ticks': change,
                           'stressed_equity_ticks': net_equity + change})
    return {
        'schema_version': 1, 'mode': 'run_risk', 'run_id': run['run_id'], 'price_scale': 100,
        'config': costs, 'strategy': run['config'].get('strategy', 'inventory_skew'),
        'summary': {'gross_pnl_ticks': final['pnl_ticks'] if net_equity is not None else None,
                    'net_pnl_ticks': net_equity, 'cost_ticks': previous_filled * unit_cost,
                    'filled_quantity': previous_filled, 'max_drawdown_ticks': max_drawdown,
                    'max_abs_inventory': max_inventory, 'max_worst_case_exposure': max_exposure,
                    'max_pending_cancel_quantity': max_pending, 'position_limit': limit,
                    'exposure_violations': violations, 'final_position': final['position'],
                    'duration_ns': duration, 'unhealthy_ns': unhealthy_ns, 'disconnected_ns': disconnected_ns,
                    'time_weighted_abs_inventory': exposure_integral / duration if duration else 0,
                    'drawdown_triggered': run['summary'].get('drawdown_triggered', False),
                    'trace_verified': run['summary']['trace_verified'],
                    'recovery_verified': run['summary']['recovery_verified']},
        'trace': trace, 'shocks': shocks,
        'notes': [
            'Derived from the complete run, not just the current replay cursor. Prices and account values use scale 100.',
            'Marks use the delivered local book, which may be stale during faults. Unavailable marks remain null.',
            'Drawdown starts from zero account PnL and uses event-sampled peaks. No annualized Sharpe or event-return VaR is inferred.',
            'Fee and slippage sensitivity deducts a constant cost per filled unit after execution; it does not rerun fills, risk checks or strategy.',
            'Shock scenarios hold final inventory fixed and revalue only the final mark. They exclude liquidity, liquidation costs and feedback.',
        ],
    }
