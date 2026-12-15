import { act, renderHook, waitFor } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { usePlayback, useResource } from '../hooks';
import { deferred } from './fixtures';

describe('usePlayback', () => {
  it('advances at the selected speed and stops at the final event', () => {
    vi.useFakeTimers();
    const { result } = renderHook(() => usePlayback(3, 'run-a'));
    act(() => { result.current.setSpeed(2); result.current.toggle(); });
    act(() => { vi.advanceTimersByTime(249); });
    expect(result.current.index).toBe(0);
    act(() => { vi.advanceTimersByTime(1); });
    expect(result.current.index).toBe(1);
    act(() => { vi.advanceTimersByTime(250); });
    expect(result.current.index).toBe(2);
    expect(result.current.playing).toBe(false);
    expect(vi.getTimerCount()).toBe(0);
  });

  it('pauses playback without continuing to advance', () => {
    vi.useFakeTimers();
    const { result } = renderHook(() => usePlayback(5, 'run-a'));
    act(() => { result.current.toggle(); });
    act(() => { vi.advanceTimersByTime(500); });
    act(() => { result.current.toggle(); });
    act(() => { vi.advanceTimersByTime(5000); });
    expect(result.current.index).toBe(1);
    expect(result.current.playing).toBe(false);
  });

  it('clamps jumps and pauses when selecting an event', () => {
    const { result } = renderHook(() => usePlayback(3, 'run-a'));
    act(() => { result.current.toggle(); });
    act(() => { result.current.jump(100); });
    expect(result.current.index).toBe(2);
    expect(result.current.playing).toBe(false);
    act(() => { result.current.jump(-5); });
    expect(result.current.index).toBe(0);
  });

  it('restarts from the first event when playing from the end', () => {
    const { result } = renderHook(() => usePlayback(3, 'run-a'));
    act(() => { result.current.jump(2); });
    act(() => { result.current.toggle(); });
    expect(result.current.index).toBe(0);
    expect(result.current.playing).toBe(true);
  });

  it('resets the cursor and timer when switching runs', () => {
    vi.useFakeTimers();
    const { result, rerender } = renderHook(({ identity }) => usePlayback(5, identity), { initialProps: { identity: 'run-a' } });
    act(() => { result.current.jump(2); result.current.toggle(); });
    rerender({ identity: 'run-b' });
    expect(result.current.index).toBe(0);
    expect(result.current.playing).toBe(false);
    expect(vi.getTimerCount()).toBe(0);
  });

  it.each([0, 1])('does not start a timer for a %i-event run', length => {
    vi.useFakeTimers();
    const { result } = renderHook(() => usePlayback(length, 'run-a'));
    act(() => { result.current.toggle(); result.current.jump(100); });
    expect(result.current.index).toBe(0);
    expect(result.current.playing).toBe(false);
    expect(vi.getTimerCount()).toBe(0);
  });

  it('clears the timer on unmount', () => {
    vi.useFakeTimers();
    const { result, unmount } = renderHook(() => usePlayback(10, 'run-a'));
    act(() => { result.current.toggle(); });
    expect(vi.getTimerCount()).toBe(1);
    unmount();
    expect(vi.getTimerCount()).toBe(0);
  });
});

describe('useResource', () => {
  it('exposes loading and data transitions', async () => {
    const pending = deferred<string>();
    const { result } = renderHook(() => useResource(() => pending.promise));
    expect(result.current.loading).toBe(true);
    await act(async () => { pending.resolve('loaded'); });
    expect(result.current.data).toBe('loaded');
    expect(result.current.loading).toBe(false);
    expect(result.current.error).toBe('');
  });

  it('shows failure and clears it when a retry succeeds', async () => {
    const loader = vi.fn<(signal: AbortSignal) => Promise<string>>().mockRejectedValueOnce(new Error('Fixture load failed')).mockResolvedValueOnce('retried');
    const { result } = renderHook(() => useResource(loader));
    await waitFor(() => expect(result.current.error).toBe('Fixture load failed'));
    expect(result.current.loading).toBe(false);
    await act(async () => { await result.current.reload(); });
    expect(result.current.data).toBe('retried');
    expect(result.current.error).toBe('');
  });

  it.each(['resolve', 'reject'] as const)('ignores a stale request that later %ss after a reload', completion => {
    return (async () => {
      const stale = deferred<string>();
      const fresh = deferred<string>();
      const signals: AbortSignal[] = [];
      const loader = vi.fn((signal: AbortSignal) => { signals.push(signal); return signals.length === 1 ? stale.promise : fresh.promise; });
      const { result } = renderHook(() => useResource(loader));
      let reloaded!: Promise<void>;
      act(() => { reloaded = result.current.reload(); });
      expect(signals[0].aborted).toBe(true);
      expect(signals[1].aborted).toBe(false);
      await act(async () => { fresh.resolve('newest'); await reloaded; });
      await act(async () => { if (completion === 'resolve') stale.resolve('obsolete'); else stale.reject(new Error('obsolete error')); });
      expect(result.current.data).toBe('newest');
      expect(result.current.error).toBe('');
      expect(result.current.loading).toBe(false);
    })();
  });

  it('uses the latest loader and aborts it on unmount', async () => {
    let activeSignal: AbortSignal | undefined;
    const first = vi.fn(async () => 'first');
    const second = vi.fn(async (signal: AbortSignal) => { activeSignal = signal; return 'second'; });
    const { result, rerender, unmount } = renderHook(({ loader }) => useResource(loader), { initialProps: { loader: first as (signal: AbortSignal) => Promise<string> } });
    await waitFor(() => expect(result.current.data).toBe('first'));
    rerender({ loader: second });
    await act(async () => { await result.current.reload(); });
    expect(result.current.data).toBe('second');
    expect(first).toHaveBeenCalledTimes(1);
    expect(second).toHaveBeenCalledTimes(1);
    unmount();
    expect(activeSignal?.aborted).toBe(true);
  });
});
