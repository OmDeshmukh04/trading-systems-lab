import { render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import App from '../App';
import type { Run, RunEntry } from '../contract';
import { jsonResponse, makeRun } from './fixtures';

// Exercise App selection and API handling without testing Recharts layout in jsdom.
vi.mock('../pages/Replay', () => ({ default: ({ run }: { run: Run }) => <p>Replay fixture: {run.run_id}</p> }));

function entry(id: string, mode = 'simulation', status = 'completed'): RunEntry {
  return { id, mode, status, created_at: '2026-10-01T00:00:00Z', seed: 42, event_count: 2, summary: {} };
}

function mockCatalog(entries: RunEntry[], runResponse?: (id: string) => Response) {
  vi.mocked(fetch).mockImplementation(async input => {
    const path = String(input);
    if (path === '/api/health') return jsonResponse({ ready: true, version: '1.0.0' });
    if (path === '/api/runs') return jsonResponse({ runs: entries });
    if (path.startsWith('/api/runs/')) {
      const id = decodeURIComponent(path.slice('/api/runs/'.length));
      if (!entries.some(item => item.id === id && item.mode === 'simulation' && item.status === 'completed')) throw new Error(`Unexpected non-simulation load: ${path}`);
      return runResponse ? runResponse(id) : jsonResponse({ ...makeRun(), run_id: id });
    }
    throw new Error(`Unexpected API route: ${path}`);
  });
}

beforeEach(() => { window.history.replaceState(null, '', '/#replay'); });

describe('App run catalog', () => {
  it('auto-selects the first completed simulation when newer catalog entries have other modes or statuses', async () => {
    mockCatalog([
      entry('measured-newest', 'measured'),
      entry('protocol-newest', 'historical_reconstruction'),
      entry('unfinished-simulation', 'simulation', 'running'),
      entry('failed-simulation', 'simulation', 'failed'),
      entry('completed-simulation'),
    ]);
    render(<App />);
    expect(await screen.findByText('Replay fixture: completed-simulation')).toBeInTheDocument();
    const picker = screen.getByRole('combobox', { name: 'Select run' });
    expect(picker).toHaveValue('api:completed-simulation');
    expect(within(picker).getAllByRole('option').map(option => (option as HTMLOptionElement).value)).toEqual(['', 'api:completed-simulation']);
    expect(vi.mocked(fetch).mock.calls.map(([path]) => String(path))).toEqual(['/api/health', '/api/runs', '/api/runs/completed-simulation']);
  });

  it('shows an empty simulation workspace when the catalog has no completed simulation', async () => {
    mockCatalog([entry('experiment', 'measured'), entry('protocol', 'historical_reconstruction'), entry('stopped', 'simulation', 'stopped')]);
    render(<App />);
    expect(await screen.findByText('No simulation run selected')).toBeInTheDocument();
    expect(screen.getByRole('combobox', { name: 'Select run' })).toHaveValue('');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(vi.mocked(fetch).mock.calls.map(([path]) => String(path))).toEqual(['/api/health', '/api/runs']);
  });

  it('preserves a manual simulation selection when the catalog is refreshed', async () => {
    const user = userEvent.setup();
    mockCatalog([entry('first'), entry('second')]);
    render(<App />);
    await screen.findByText('Replay fixture: first');
    await user.selectOptions(screen.getByRole('combobox', { name: 'Select run' }), 'api:second');
    await screen.findByText('Replay fixture: second');
    await user.click(screen.getByRole('button', { name: 'Refresh run list' }));
    await waitFor(() => expect(screen.getByRole('button', { name: 'Refresh run list' })).toBeEnabled());
    expect(screen.getByRole('combobox', { name: 'Select run' })).toHaveValue('api:second');
    expect(screen.getByText('Replay fixture: second')).toBeInTheDocument();
    expect(vi.mocked(fetch).mock.calls.filter(([path]) => path === '/api/runs/first')).toHaveLength(1);
  });

  it('can retry a failed selected-run load without showing malformed data', async () => {
    const user = userEvent.setup();
    let attempts = 0;
    mockCatalog([entry('retry-run')], id => ++attempts === 1
      ? jsonResponse({ error: { code: 'fixture_failure', message: 'Fixture run unavailable' } }, 503)
      : jsonResponse({ ...makeRun(), run_id: id }));
    render(<App />);
    expect(await screen.findByRole('alert')).toHaveTextContent('Fixture run unavailable (fixture_failure)');
    expect(screen.queryByText('Replay fixture: retry-run')).not.toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Retry' }));
    expect(await screen.findByText('Replay fixture: retry-run')).toBeInTheDocument();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(attempts).toBe(2);
  });
});
