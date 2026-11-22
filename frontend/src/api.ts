export type RelayState = 'ON' | 'OFF' | 'UNKNOWN'
/** relay = on/off output, input = digital sensor/button, analog = ADC 0..4095 */
export type ChannelKind = 'relay' | 'input' | 'analog'

export interface Channel {
  id: number; kind: ChannelKind; gpio: number; activeLow: boolean; label: string
  defaultPolicy: 'off' | 'on' | 'restore'
  /** ON/OFF for relay and input, a number string 0..4095 for analog */
  state: RelayState | string; reportedAt: number
}
export interface GpioPin {
  gpio: number; name: string; level: 'safe' | 'caution' | 'input-only' | 'blocked'
  out: boolean; in: boolean; adc: boolean; pullup: boolean; note: string
}
export interface Device {
  id: string; name: string; model: string; firmware: string; online: boolean; lastSeen: number
  rssi: number | null; ssid: string; ip: string; hasKey: boolean; channels: Channel[]; createdAt: number
}
export interface Widget {
  id: number; deviceId: string | null; channelId: number | null; title: string; icon: string
  group: string; color: string; width: number; height: number; sortOrder: number
  widgetType: 'toggle' | 'momentary'; autoOffSec: number
}
export interface EventItem { id: number; deviceId: string; type: string; ts: number; meta: Record<string, unknown> }
export interface WifiOp { operationId: string; deviceId: string; state: string; ssid: string; createdAt: number; expiresAt: number; detail: string }
export interface User { id: number; username: string; role: string }

export class ApiError extends Error {
  constructor(public status: number, message: string, public body?: any) { super(message) }
}

export async function api<T = any>(method: string, path: string, body?: unknown): Promise<T> {
  const res = await fetch(path, {
    method,
    credentials: 'same-origin',
    headers: { 'Content-Type': 'application/json', 'X-RelayHub': '1' },
    body: body === undefined ? undefined : JSON.stringify(body),
  })
  if (res.status === 204) return undefined as T
  const data = await res.json().catch(() => ({}))
  if (!res.ok) {
    if (res.status === 401 && !path.startsWith('/api/auth/login')) window.dispatchEvent(new Event('rh:unauthorized'))
    throw new ApiError(res.status, data.error || res.statusText, data)
  }
  return data as T
}

export function timeAgo(ts: number) {
  if (!ts) return 'never'
  const s = Math.max(0, Math.floor(Date.now() / 1000 - ts))
  if (s < 10) return 'just now'
  if (s < 60) return `${s}s ago`
  if (s < 3600) return `${Math.floor(s / 60)}m ago`
  if (s < 86400) return `${Math.floor(s / 3600)}h ago`
  return `${Math.floor(s / 86400)}d ago`
}
