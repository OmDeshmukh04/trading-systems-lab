import { fireEvent, render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { EventInspector, EventTimeline } from '../pages/Replay';
import { ReplayTransport } from '../components/Common';
import { usePlayback } from '../hooks';
import { makeEvent, makeRun } from './fixtures';

describe('event inspector references', () => {
  it.each([0, '0', null])('does not turn sentinel order %s or cause zero into a navigation link', orderId => {
    const run = makeRun([makeEvent(1, { order_id: orderId })]);
    render(<EventInspector run={run} event={run.events[0]} onSelect={vi.fn()} onOrder={vi.fn()} />);
    expect(screen.queryByRole('button', { name: /^Order / })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: /^Cause #/ })).not.toBeInTheDocument();
    expect(screen.getByText('Raw payload')).toBeInTheDocument();
  });

  it('hides a null cause and empty order ID', () => {
    const run = makeRun([makeEvent(1, { order_id: '', cause_seq: null })]);
    render(<EventInspector run={run} event={run.events[0]} onSelect={vi.fn()} onOrder={vi.fn()} />);
    expect(screen.queryByRole('button')).not.toBeInTheDocument();
  });

  it('navigates using the actual order key and source event index rather than its sequence', async () => {
    const user = userEvent.setup();
    const run = makeRun([makeEvent(10), makeEvent(20, { order_id: 101, cause_seq: 10 })]);
    const onSelect = vi.fn();
    const onOrder = vi.fn();
    render(<EventInspector run={run} event={run.events[1]} onSelect={onSelect} onOrder={onOrder} />);
    await user.click(screen.getByRole('button', { name: 'Order 101' }));
    await user.click(screen.getByRole('button', { name: 'Cause #10' }));
    expect(onOrder).toHaveBeenCalledWith('101');
    expect(onSelect).toHaveBeenCalledWith(0);
  });

  it('disables a positive cause absent from the trace', async () => {
    const onSelect = vi.fn();
    const run = makeRun([makeEvent(10, { cause_seq: 9 })]);
    render(<EventInspector run={run} event={run.events[0]} onSelect={onSelect} onOrder={vi.fn()} />);
    const cause = screen.getByRole('button', { name: 'Cause #9' });
    expect(cause).toBeDisabled();
    await userEvent.setup().click(cause);
    expect(onSelect).not.toHaveBeenCalled();
  });

  it('renders an empty state without a selected event', () => {
    render(<EventInspector run={makeRun()} onSelect={vi.fn()} onOrder={vi.fn()} />);
    expect(screen.getByText('No event selected')).toBeInTheDocument();
  });
});

describe('event timeline', () => {
  const run = makeRun(Array.from({ length: 55 }, (_, index) => makeEvent(index + 1, index === 52 ? { kind: 'fill_report', health: 'stale', order_id: 101 } : {})));

  it('paginates in groups of 50 and selects the original event index', async () => {
    const user = userEvent.setup();
    const onSelect = vi.fn();
    render(<EventTimeline run={run} index={0} onSelect={onSelect} />);
    expect(screen.getAllByRole('row')).toHaveLength(51);
    expect(screen.getByRole('button', { name: 'Previous page' })).toBeDisabled();
    await user.click(screen.getByRole('button', { name: 'Next page' }));
    expect(screen.getAllByRole('row')).toHaveLength(6);
    await user.click(screen.getByRole('button', { name: 'Inspect event 53' }));
    expect(onSelect).toHaveBeenCalledWith(52);
    expect(screen.getByRole('button', { name: 'Next page' })).toBeDisabled();
  });

  it('combines UI filters, resets pagination and shows an explicit empty result', async () => {
    const user = userEvent.setup();
    render(<EventTimeline run={run} index={0} onSelect={vi.fn()} />);
    await user.click(screen.getByRole('button', { name: 'Next page' }));
    await user.selectOptions(screen.getByRole('combobox', { name: 'Filter event kind' }), 'fill_report');
    await user.selectOptions(screen.getByRole('combobox', { name: 'Filter feed health' }), 'stale');
    await user.type(screen.getByRole('textbox', { name: 'Search events or order ID' }), '101');
    expect(screen.getAllByRole('row')).toHaveLength(2);
    expect(screen.getByRole('button', { name: 'Inspect event 53' })).toBeInTheDocument();
    expect(screen.getByText('1-1 of 1')).toBeInTheDocument();
    await user.selectOptions(screen.getByRole('combobox', { name: 'Filter feed health' }), 'live');
    expect(screen.getByText('No matching events')).toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
  });

  it('follows external cursor changes to the containing page and marks the selected row', () => {
    const { rerender } = render(<EventTimeline run={run} index={0} onSelect={vi.fn()} />);
    rerender(<EventTimeline run={run} index={52} onSelect={vi.fn()} />);
    const row = screen.getByRole('row', { selected: true });
    expect(within(row).getByRole('button', { name: 'Inspect event 53' })).toBeInTheDocument();
    expect(screen.getByText('51-55 of 55')).toBeInTheDocument();
  });
});

function TransportHarness({ length = 3 }: { length?: number }) {
  const events = Array.from({ length }, (_, index) => ({ seq: (index + 1) * 10, time_ns: (index + 1) * 100 }));
  const playback = usePlayback(events.length, 'fixture');
  return <ReplayTransport playback={playback} events={events} />;
}

describe('replay transport', () => {
  it('steps, jumps by sequence and scrubs using event indices', async () => {
    const user = userEvent.setup();
    render(<TransportHarness />);
    expect(screen.getByRole('button', { name: 'Previous event' })).toBeDisabled();
    await user.click(screen.getByRole('button', { name: 'Next event' }));
    expect(screen.getByText('200 ns')).toBeInTheDocument();
    const sequence = screen.getByRole('spinbutton', { name: 'Jump to sequence' });
    await user.clear(sequence);
    await user.type(sequence, '30');
    await user.click(screen.getByRole('button', { name: /^Jump$/ }));
    expect(screen.getByText('300 ns')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Next event' })).toBeDisabled();
    fireEvent.change(screen.getByRole('slider', { name: 'Replay position' }), { target: { value: '0' } });
    expect(sequence).toHaveValue(10);
  });

  it('does not move the cursor for a nonexistent sequence and clears the error on a valid jump', async () => {
    const user = userEvent.setup();
    render(<TransportHarness />);
    const sequence = screen.getByRole('spinbutton', { name: 'Jump to sequence' });
    await user.clear(sequence);
    await user.type(sequence, '15');
    await user.click(screen.getByRole('button', { name: /^Jump$/ }));
    expect(screen.getByRole('alert')).toHaveTextContent('Sequence not found');
    expect(screen.getByText('100 ns')).toBeInTheDocument();
    await user.clear(sequence);
    await user.type(sequence, '20');
    await user.click(screen.getByRole('button', { name: /^Jump$/ }));
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.getByText('200 ns')).toBeInTheDocument();
  });

  it('exposes speed and play/pause controls with accessible labels', async () => {
    const user = userEvent.setup();
    render(<TransportHarness />);
    await user.selectOptions(screen.getByRole('combobox', { name: 'Playback speed' }), '0.25');
    expect(screen.getByRole('combobox', { name: 'Playback speed' })).toHaveValue('0.25');
    await user.click(screen.getByRole('button', { name: 'Play replay' }));
    await user.click(screen.getByRole('button', { name: 'Pause replay' }));
    expect(screen.getByRole('button', { name: 'Play replay' })).toBeEnabled();
  });

  it('disables event actions when the trace is empty', () => {
    render(<TransportHarness length={0} />);
    for (const button of screen.getAllByRole('button')) expect(button).toBeDisabled();
    expect(screen.getByRole('slider')).toBeDisabled();
    expect(screen.getByRole('spinbutton')).toBeDisabled();
  });
});
