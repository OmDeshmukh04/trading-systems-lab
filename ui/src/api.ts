import { z } from 'zod';

export function parseContract<T>(schema: z.ZodType<T>, value: unknown, source: string): T {
  const result = schema.safeParse(value);
  if (!result.success) {
    const issues = result.error.issues.slice(0, 4).map(issue => `${issue.path.join('.') || 'payload'}: ${issue.message}`).join('; ');
    throw new Error(`API contract mismatch (${source}): ${issues}`);
  }
  return result.data;
}

export async function request<T>(path: string, schema: z.ZodType<T>, body?: unknown, signal?: AbortSignal): Promise<T> {
  const response = await fetch(path, {
    method: body === undefined ? 'GET' : 'POST',
    headers: body === undefined ? { Accept: 'application/json' } : { Accept: 'application/json', 'Content-Type': 'application/json' },
    ...(body === undefined ? {} : { body: JSON.stringify(body) }), signal,
  });
  const text = await response.text();
  let value: unknown;
  try { value = JSON.parse(text); }
  catch { throw new Error(`${path}: ${response.ok ? 'Expected a JSON response' : `HTTP ${response.status}`}`); }
  if (!response.ok) {
    const error = z.object({ error: z.union([z.string(), z.object({ code: z.string(), message: z.string() })]) }).safeParse(value);
    if (error.success) {
      const detail = error.data.error;
      throw new Error(typeof detail === 'string' ? detail : `${detail.message} (${detail.code})`);
    }
    throw new Error(`${path}: HTTP ${response.status}`);
  }
  return parseContract(schema, value, path);
}

export const errorText = (error: unknown) => error instanceof Error ? error.message : String(error);
export const describe = (value: unknown): string => typeof value === 'string' ? value : value == null ? '-' : JSON.stringify(value);
export const format = (value: number, digits = 0) => new Intl.NumberFormat('en-US', { maximumFractionDigits: digits }).format(value);
export const money = (ticks: number, scale = 100) => new Intl.NumberFormat('en-US', { minimumFractionDigits: Math.log10(scale), maximumFractionDigits: Math.log10(scale) }).format(ticks / scale);
export const orderKey = (id: string | number | null | undefined) => id == null ? '' : String(id);

export function downloadJSON(value: unknown, name: string) {
  const url = URL.createObjectURL(new Blob([JSON.stringify(value, null, 2)], { type: 'application/json' }));
  const anchor = document.createElement('a');
  anchor.href = url;
  anchor.download = name.replace(/[^a-zA-Z0-9_.-]/g, '_');
  anchor.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

export function fileBase64(file: File): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onerror = () => reject(new Error('Could not read the selected file'));
    reader.onload = () => resolve(String(reader.result).split(',')[1]);
    reader.readAsDataURL(file);
  });
}
