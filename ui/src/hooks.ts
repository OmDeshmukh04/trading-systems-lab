import { useCallback, useEffect, useRef, useState } from 'react';
import { errorText } from './api';

export function useResource<T>(loader: (signal: AbortSignal) => Promise<T>) {
  const [data, setData] = useState<T>();
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState('');
  const loaderRef = useRef(loader);
  loaderRef.current = loader;
  const controller = useRef<AbortController | null>(null);
  const reload = useCallback(async () => {
    controller.current?.abort();
    const active = new AbortController();
    controller.current = active;
    setLoading(true);
    setError('');
    try {
      const result = await loaderRef.current(active.signal);
      if (!active.signal.aborted) setData(result);
    } catch (cause) {
      if (!active.signal.aborted) setError(errorText(cause));
    } finally {
      if (!active.signal.aborted) setLoading(false);
    }
  }, []);
  useEffect(() => { void reload(); return () => controller.current?.abort(); }, [reload]);
  return { data, setData, loading, error, reload };
}

export function usePlayback(length: number, identity: string) {
  const [index, setIndex] = useState(0);
  const [playing, setPlaying] = useState(false);
  const [speed, setSpeed] = useState(1);
  useEffect(() => { setIndex(0); setPlaying(false); }, [identity]);
  useEffect(() => {
    if (!playing || length < 2) return;
    const timer = window.setInterval(() => setIndex(value => Math.min(value + 1, length - 1)), 500 / speed);
    return () => clearInterval(timer);
  }, [playing, speed, length]);
  useEffect(() => { if (index >= length - 1) setPlaying(false); }, [index, length]);
  const jump = useCallback((next: number) => {
    setIndex(Math.max(0, Math.min(length - 1, next)));
    setPlaying(false);
  }, [length]);
  const toggle = () => {
    if (length < 2) return;
    if (index >= length - 1) setIndex(0);
    setPlaying(value => !value);
  };
  return { index: Math.min(index, Math.max(0, length - 1)), playing, speed, setSpeed, jump, toggle };
}
export type Playback = ReturnType<typeof usePlayback>;
