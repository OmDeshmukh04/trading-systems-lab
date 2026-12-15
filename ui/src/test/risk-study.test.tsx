import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import Risk from '../pages/Risk';
import Studies from '../pages/Studies';
import { runRiskSchema, studySchema, type RunRisk, type Study } from '../contract';
import { jsonResponse, makeRun } from './fixtures';

vi.mock('recharts', async importOriginal => ({ ...(await importOriginal<typeof import('recharts')>()), ResponsiveContainer: () => null }));

function riskFixture(): RunRisk {
  return { schema_version: 1, mode: 'run_risk', run_id: 'synthetic-test-run', price_scale: 100,
    strategy: 'inventory_skew', config: { fee_ticks: 0, slippage_ticks: 0 }, notes: ['Synthetic test fixture'], trace: [], shocks: [],
    summary: { gross_pnl_ticks: 50, net_pnl_ticks: 50, cost_ticks: 0, filled_quantity: 10, max_drawdown_ticks: 25,
      max_abs_inventory: 5, max_worst_case_exposure: 10, max_pending_cancel_quantity: 5, position_limit: 20,
      exposure_violations: 0, final_position: 0, duration_ns: 50000, unhealthy_ns: 1000, disconnected_ns: 1000,
      time_weighted_abs_inventory: 2.5, drawdown_triggered: false, trace_verified: true, recovery_verified: true } };
}
function studyFixture(): Study {
  const summary = riskFixture().summary;
  return { schema_version: 1, mode: 'scenario_study', study_id: 'fixture-study', config: {}, notes: [],
    summary: { runs: 1, all_verified: true },
    rows: [{ ...summary, variant: 'microprice', seed: 42, run_id: 'child-fixture', config: makeRun().config, paired_pnl_delta_ticks: 10 }],
    aggregates: [{ variant: 'microprice', runs: 1, median_pnl_ticks: 50, min_pnl_ticks: 50, max_pnl_ticks: 50, median_drawdown_ticks: 25, max_exposure: 10 }] };
}

describe('run risk integration', () => {
  it('loads persisted risk and applies costs only on explicit submission', async () => {
    vi.mocked(fetch).mockResolvedValue(jsonResponse(riskFixture()));
    render(<Risk run={makeRun()} entries={[]} selection="api:synthetic-test-run" onSelect={vi.fn()} loading={false} runError="" />);
    expect(await screen.findByText('Net marked PnL')).toBeInTheDocument();
    expect(screen.getByText('0.50')).toBeInTheDocument();
    fireEvent.change(screen.getByRole('spinbutton', { name: 'Fee per filled unit ticks' }), { target: { value: '1.5' } });
    expect(fetch).toHaveBeenCalledTimes(1);
    await userEvent.setup().click(screen.getByRole('button', { name: 'Apply sensitivity' }));
    await waitFor(() => expect(fetch).toHaveBeenCalledTimes(2));
    expect(fetch).toHaveBeenLastCalledWith('/api/runs/synthetic-test-run/risk', expect.objectContaining({ body: JSON.stringify({ fee_ticks: 1.5, slippage_ticks: 0 }) }));
  });

  it('does not submit an imported trace as a server-owned run', () => {
    render(<Risk run={makeRun()} entries={[]} selection="import:fixture" onSelect={vi.fn()} loading={false} runError="" />);
    expect(screen.getByText('Risk analysis requires a persisted server run')).toBeInTheDocument();
    expect(fetch).not.toHaveBeenCalled();
  });

  it('rejects malformed metrics and offers retry', async () => {
    vi.mocked(fetch).mockResolvedValue(jsonResponse({ schema_version: 1 }));
    render(<Risk run={makeRun()} entries={[]} selection="api:synthetic-test-run" onSelect={vi.fn()} loading={false} runError="" />);
    expect(await screen.findByRole('alert')).toHaveTextContent('API contract mismatch');
    expect(screen.getByRole('button', { name: 'Retry' })).toBeInTheDocument();
  });

  it('allows unavailable marks but rejects nonfinite risk metrics', () => {
    const data = riskFixture(); data.summary.net_pnl_ticks = null;
    expect(runRiskSchema.safeParse(data).success).toBe(true);
    data.summary.max_drawdown_ticks = Infinity;
    expect(runRiskSchema.safeParse(data).success).toBe(false);
  });
});

describe('scenario studies', () => {
  it('submits the selected run configuration and opens an actual child run', async () => {
    vi.mocked(fetch).mockResolvedValueOnce(jsonResponse({ available: false })).mockResolvedValueOnce(jsonResponse(studyFixture()));
    const onRun = vi.fn();
    render(<Studies run={makeRun()} onRun={onRun} />);
    await screen.findByText('No scenario comparison yet');
    await userEvent.setup().click(screen.getByRole('button', { name: 'Run paired study' }));
    expect(await screen.findByText('Variant comparison')).toBeInTheDocument();
    const body = JSON.parse(String(vi.mocked(fetch).mock.calls[1][1]?.body));
    expect(body).toEqual({ config: { ...makeRun().config, rounds: 12 }, sweep: 'strategy', seed_count: 3 });
    await userEvent.setup().click(screen.getByRole('button', { name: 'Open run child-fixture' }));
    expect(onRun).toHaveBeenCalledWith('child-fixture');
  });

  it('does not accept a study missing its correctness gate', () => {
    const data = studyFixture();
    expect(studySchema.safeParse(data).success).toBe(true);
    expect(studySchema.safeParse({ ...data, summary: { runs: 1 } }).success).toBe(false);
  });
});
