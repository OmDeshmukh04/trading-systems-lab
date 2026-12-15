import { describe, expect, it, vi } from 'vitest';
import { z } from 'zod';
import { describe as describeValue, downloadJSON, fileBase64, money, orderKey, parseContract, request } from '../api';
import { healthSchema } from '../contract';
import { jsonResponse } from './fixtures';

describe('validated requests', () => {
  it('uses GET by default, forwards cancellation and validates the response', async () => {
    const controller = new AbortController();
    vi.mocked(fetch).mockResolvedValue(jsonResponse({ ready: true, version: '1.0.0' }));
    await expect(request('/api/health', healthSchema, undefined, controller.signal)).resolves.toEqual({ ready: true, version: '1.0.0' });
    expect(fetch).toHaveBeenCalledWith('/api/health', { method: 'GET', headers: { Accept: 'application/json' }, signal: controller.signal });
  });

  it('sends an explicit empty body as POST JSON', async () => {
    vi.mocked(fetch).mockResolvedValue(jsonResponse({ ready: true, version: '1.0.0' }));
    await request('/api/replay', healthSchema, {});
    expect(fetch).toHaveBeenCalledWith('/api/replay', expect.objectContaining({ method: 'POST', body: '{}', headers: { Accept: 'application/json', 'Content-Type': 'application/json' } }));
  });

  it.each([
    [{ error: { code: 'invalid_input', message: 'Rounds out of range' } }, 'Rounds out of range (invalid_input)'],
    [{ error: 'Engine unavailable' }, 'Engine unavailable'],
    [{ unrelated: 'error' }, '/api/runs: HTTP 400'],
  ])('reports the server error without accepting it as successful data', async (payload, message) => {
    vi.mocked(fetch).mockResolvedValue(jsonResponse(payload, 400));
    await expect(request('/api/runs', healthSchema)).rejects.toThrow(message);
  });

  it.each([[200, 'Expected a JSON response'], [503, 'HTTP 503']])('handles non-JSON HTTP %i responses', async (status, message) => {
    vi.mocked(fetch).mockResolvedValue(new Response('<html>Not JSON</html>', { status }));
    await expect(request('/api/health', healthSchema)).rejects.toThrow(`/api/health: ${message}`);
  });

  it('rejects malformed success data with the API route and field path', async () => {
    vi.mocked(fetch).mockResolvedValue(jsonResponse({ ready: 'yes', version: '1.0.0' }));
    await expect(request('/api/health', healthSchema)).rejects.toThrow(/API contract mismatch \(\/api\/health\): ready:/);
  });

  it('preserves network and abort failures for resource handling', async () => {
    const error = new DOMException('Request aborted', 'AbortError');
    vi.mocked(fetch).mockRejectedValue(error);
    await expect(request('/api/health', healthSchema)).rejects.toBe(error);
  });

  it('bounds contract diagnostics to four issues', () => {
    const schema = z.object({ a: z.number(), b: z.number(), c: z.number(), d: z.number(), e: z.number() });
    expect(() => parseContract(schema, {}, 'fixture')).toThrow(/a:.*b:.*c:.*d:/);
    expect(() => parseContract(schema, {}, 'fixture')).not.toThrow(/e: Invalid input/);
  });
});

describe('formatting and files', () => {
  it('preserves numeric and string IDs without mistaking null for an ID', () => {
    expect(orderKey(101)).toBe('101');
    expect(orderKey('000101')).toBe('000101');
    expect(orderKey(null)).toBe('');
    expect(orderKey(undefined)).toBe('');
  });

  it('uses the requested price scale and preserves signed values', () => {
    expect(money(-12345)).toBe('-123.45');
    expect(money(1234567, 10000)).toBe('123.4567');
    expect(describeValue({ code: 'gap' })).toBe('{"code":"gap"}');
    expect(describeValue(null)).toBe('-');
  });

  it('encodes binary file bytes rather than a data-URL prefix or decoded text', async () => {
    const file = new File([new Uint8Array([0, 255, 16, 65])], 'fixture.itch');
    await expect(fileBase64(file)).resolves.toBe('AP8QQQ==');
  });

  it('sanitizes export filenames and releases the temporary object URL', () => {
    vi.useFakeTimers();
    const createObjectURL = vi.fn(() => 'blob:synthetic-test');
    const revokeObjectURL = vi.fn();
    class TestURL extends URL {
      static createObjectURL = createObjectURL;
      static revokeObjectURL = revokeObjectURL;
    }
    vi.stubGlobal('URL', TestURL);
    let downloaded: HTMLAnchorElement | undefined;
    vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(function (this: HTMLAnchorElement) { downloaded = this; });
    downloadJSON({ fixture: true }, '../run:42?.json');
    expect(downloaded?.download).toBe('.._run_42_.json');
    expect(downloaded?.href).toBe('blob:synthetic-test');
    expect(createObjectURL).toHaveBeenCalledWith(expect.objectContaining({ type: 'application/json' }));
    expect(revokeObjectURL).not.toHaveBeenCalled();
    vi.advanceTimersByTime(1000);
    expect(revokeObjectURL).toHaveBeenCalledWith('blob:synthetic-test');
  });
});
