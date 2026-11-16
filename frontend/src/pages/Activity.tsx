import { useEffect, useState } from 'react'
import { Activity as Act, ArrowDownCircle, ArrowUpCircle, Ban, Clock, KeyRound, LogIn, Wifi, Settings2, Zap } from 'lucide-react'
import { api, type EventItem } from '../api'
import { useStore } from '../store'
import { PageHeader } from '../components/ui'

function describe(e: EventItem): { icon: typeof Act; tone: string; text: string } {
  const m = e.meta || {}
  const ch = m.channel !== undefined ? ` ch${m.channel}` : ''
  switch (e.type) {
    case 'online': return { icon: ArrowUpCircle, tone: 'text-emerald-500', text: `${e.deviceId} came online${m.ssid ? ` via ${m.ssid}` : ''}` }
    case 'offline': return { icon: ArrowDownCircle, tone: 'text-rose-500', text: `${e.deviceId} went offline${m.reason ? ` (${m.reason})` : ''}` }
    case 'relay_command': return { icon: Zap, tone: 'text-sky-500', text: `${m.by} requested ${e.deviceId}${ch} → ${m.state}` }
    case 'relay_ack': return { icon: Zap, tone: m.status === 'applied' ? 'text-emerald-500' : 'text-amber-500', text: `${e.deviceId}${ch} reported ${m.state} (${m.status})` }
    case 'relay_timeout': return { icon: Clock, tone: 'text-amber-500', text: `${e.deviceId}${ch}: no acknowledgement, state unknown` }
    case 'login': return { icon: LogIn, tone: 'text-zinc-500', text: `${m.user} signed in` }
    case 'login_failed': return { icon: Ban, tone: 'text-rose-500', text: `Failed sign-in for "${m.username}"` }
    case 'password_changed': return { icon: KeyRound, tone: 'text-zinc-500', text: `${m.user} changed password` }
    default:
      if (e.type.startsWith('wifi')) return { icon: Wifi, tone: 'text-violet-500', text: `${e.deviceId}: ${e.type.replace(/_/g, ' ')}${m.ssid ? ` (${m.ssid})` : ''}${m.detail ? ` – ${m.detail}` : ''}` }
      return { icon: Settings2, tone: 'text-zinc-500', text: `${e.deviceId ? e.deviceId + ': ' : ''}${e.type.replace(/_/g, ' ')}${m.detail ? ` – ${m.detail}` : ''}` }
  }
}

export function EventRow({ e }: { e: EventItem }) {
  const { icon: I, tone, text } = describe(e)
  return (
    <li className="flex items-start gap-3 px-5 py-3">
      <I size={16} className={`mt-0.5 shrink-0 ${tone}`} />
      <span className="min-w-0 flex-1 text-sm">{text}</span>
      <time className="muted shrink-0 text-xs tabular-nums">{new Date(e.ts * 1000).toLocaleTimeString()}</time>
    </li>
  )
}

export default function Activity() {
  const { events: live } = useStore()
  const [items, setItems] = useState<EventItem[]>([])
  const [more, setMore] = useState(true)
  const [device, setDevice] = useState('')
  const { devices } = useStore()
  const load = async (before?: number) => {
    const q = new URLSearchParams({ limit: '50' })
    if (before) q.set('before', String(before))
    if (device) q.set('device', device)
    const r = await api<EventItem[]>('GET', `/api/events?${q}`)
    setItems(x => before ? [...x, ...r] : r); setMore(r.length === 50)
  }
  useEffect(() => { load() }, [device]) // eslint-disable-line
  const merged = [...live.filter(e => !items.some(i => i.id === e.id) && (!device || e.deviceId === device) && e.id > (items[0]?.id ?? 0)), ...items]
  return (
    <>
      <PageHeader title="Activity" sub="Commands, acknowledgements, connectivity and configuration changes. Secrets are never logged."
        actions={
          <select className="input w-48" value={device} onChange={e => setDevice(e.target.value)} aria-label="Filter by device">
            <option value="">All devices</option>
            {devices.map(d => <option key={d.id} value={d.id}>{d.name}</option>)}
          </select>
        } />
      <div className="card">
        <ul className="divide-y divide-zinc-100 dark:divide-white/[0.05]">
          {merged.map(e => <EventRow key={e.id} e={e} />)}
          {merged.length === 0 && <li className="muted px-5 py-8 text-center text-sm">No events.</li>}
        </ul>
        {more && merged.length > 0 && (
          <div className="border-t border-zinc-100 p-3 text-center dark:border-white/[0.05]">
            <button className="btn-ghost" onClick={() => load(items[items.length - 1]?.id)}>Load older</button>
          </div>
        )}
      </div>
    </>
  )
}
