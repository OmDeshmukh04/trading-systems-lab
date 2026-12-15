import { act, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { NewRunModal } from '../components/NewRunModal';
import { deferred, jsonResponse, makeRun } from './fixtures';

describe('new simulation dialog', () => {
  it('submits the edited configuration and disables duplicate actions while running', async () => {
    const user = userEvent.setup();
    const response = deferred<Response>();
    const onCreated = vi.fn();
    vi.mocked(fetch).mockReturnValue(response.promise);
    render(<NewRunModal onClose={vi.fn()} onCreated={onCreated} />);
    const seed = screen.getByRole('spinbutton', { name: 'Seed' });
    await user.clear(seed);
    await user.type(seed, '73');
    await user.selectOptions(screen.getByRole('combobox', { name: 'Fault injection' }), 'gap');
    await user.click(screen.getByRole('button', { name: 'Run simulation' }));
    expect(screen.getByRole('status')).toHaveTextContent('Simulation running');
    expect(screen.getByRole('button', { name: 'Run simulation' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Cancel' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Close dialog' })).toBeDisabled();
    expect(seed).toBeDisabled();
    expect(fetch).toHaveBeenCalledTimes(1);
    const [path, options] = vi.mocked(fetch).mock.calls[0];
    expect(path).toBe('/api/runs');
    expect(JSON.parse(String(options?.body))).toEqual({ ...makeRun().config, seed: 73, fault: 'gap' });
    const run = makeRun();
    await act(async () => { response.resolve(jsonResponse(run)); });
    await waitFor(() => expect(onCreated).toHaveBeenCalledWith(run));
    expect(screen.queryByRole('status')).not.toBeInTheDocument();
  });

  it('displays the backend validation message and permits retry', async () => {
    const user = userEvent.setup();
    const onCreated = vi.fn();
    vi.mocked(fetch).mockResolvedValueOnce(jsonResponse({ error: { code: 'invalid_input', message: 'Fixture validation failed' } }, 400)).mockResolvedValueOnce(jsonResponse(makeRun()));
    render(<NewRunModal onClose={vi.fn()} onCreated={onCreated} />);
    await user.click(screen.getByRole('button', { name: 'Run simulation' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('Fixture validation failed (invalid_input)');
    expect(onCreated).not.toHaveBeenCalled();
    await user.click(screen.getByRole('button', { name: 'Run simulation' }));
    await waitFor(() => expect(onCreated).toHaveBeenCalledTimes(1));
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('rejects a malformed successful API response instead of accepting a run', async () => {
    const onCreated = vi.fn();
    vi.mocked(fetch).mockResolvedValue(jsonResponse({ schema_version: 2 }));
    render(<NewRunModal onClose={vi.fn()} onCreated={onCreated} />);
    await userEvent.setup().click(screen.getByRole('button', { name: 'Run simulation' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('API contract mismatch (/api/runs)');
    expect(onCreated).not.toHaveBeenCalled();
  });

  it('enforces form bounds before issuing a request, including quote quantity versus position limit', async () => {
    const user = userEvent.setup();
    render(<NewRunModal onClose={vi.fn()} onCreated={vi.fn()} />);
    const rounds = screen.getByRole('spinbutton', { name: 'Rounds' });
    expect(rounds).toHaveAttribute('min', '2');
    expect(rounds).toHaveAttribute('max', '100');
    await user.clear(rounds);
    await user.type(rounds, '1');
    await user.click(screen.getByRole('button', { name: 'Run simulation' }));
    expect(rounds).toBeInvalid();
    expect(fetch).not.toHaveBeenCalled();
    const limit = screen.getByRole('spinbutton', { name: 'Maximum position' });
    await user.clear(limit);
    await user.type(limit, '3');
    expect(screen.getByRole('spinbutton', { name: 'Quote quantity' })).toHaveAttribute('max', '3');
    expect(screen.getByRole('spinbutton', { name: 'Quote quantity' })).toBeInvalid();
  });

  it('closes without creating a run when canceled', async () => {
    const onClose = vi.fn();
    render(<NewRunModal onClose={onClose} onCreated={vi.fn()} />);
    expect(screen.getByRole('dialog', { name: 'New simulation run' })).toBeInTheDocument();
    await userEvent.setup().click(screen.getByRole('button', { name: 'Cancel' }));
    expect(onClose).toHaveBeenCalledTimes(1);
    expect(fetch).not.toHaveBeenCalled();
  });
});
