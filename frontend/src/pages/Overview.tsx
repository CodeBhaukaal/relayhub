import { useEffect, useState } from 'react'
import { Link } from 'react-router-dom'
import { Cpu, Wifi, WifiOff, ToggleRight, ToggleLeft, HelpCircle } from 'lucide-react'
import { api, timeAgo } from '../api'
import { useStore } from '../store'
import { PageHeader, StatusDot } from '../components/ui'
import { EventRow } from './Activity'

export default function Overview() {
  const { devices, events, broker } = useStore()
  const [, tick] = useState(0)
  useEffect(() => { const t = setInterval(() => tick(x => x + 1), 15000); return () => clearInterval(t) }, [])
  useEffect(() => { api('GET', '/api/overview').catch(() => {}) }, [])
  const chans = devices.flatMap(d => d.channels.filter(c => (c.kind || 'relay') === 'relay').map(c => ({ ...c, online: d.online })))
  const stats = [
    { label: 'Devices', value: devices.length, icon: Cpu, tone: 'text-zinc-500' },
    { label: 'Online', value: devices.filter(d => d.online).length, icon: Wifi, tone: 'text-emerald-500' },
    { label: 'Offline', value: devices.filter(d => !d.online).length, icon: WifiOff, tone: 'text-rose-500' },
    { label: 'Relays ON', value: chans.filter(c => c.state === 'ON').length, icon: ToggleRight, tone: 'text-emerald-500' },
    { label: 'Relays OFF', value: chans.filter(c => c.state === 'OFF').length, icon: ToggleLeft, tone: 'text-zinc-500' },
    { label: 'Unknown', value: chans.filter(c => c.state === 'UNKNOWN').length, icon: HelpCircle, tone: 'text-amber-500' },
  ]
  return (
    <>
      <PageHeader title="Overview" sub={broker ? 'Backend is connected to EMQX.' : 'Backend is NOT connected to EMQX — controls are unavailable.'} />
      <div className="grid grid-cols-2 gap-3 sm:grid-cols-3 lg:grid-cols-6">
        {stats.map(({ label, value, icon: I, tone }) => (
          <div key={label} className="card p-4">
            <I size={18} className={tone} />
            <div className="mt-3 text-2xl font-semibold tabular-nums">{value}</div>
            <div className="muted text-xs">{label}</div>
          </div>
        ))}
      </div>
      <div className="mt-6 grid gap-6 lg:grid-cols-5">
        <section className="card lg:col-span-2">
          <h2 className="border-b border-zinc-200 px-5 py-4 text-sm font-semibold dark:border-white/[0.07]">Device health</h2>
          <ul className="divide-y divide-zinc-100 dark:divide-white/[0.05]">
            {devices.length === 0 && <li className="muted px-5 py-6 text-sm">No devices yet. <Link className="text-emerald-500" to="/devices">Add one</Link>.</li>}
            {devices.map(d => (
              <li key={d.id}>
                <Link to={`/devices/${d.id}`} className="flex items-center gap-3 px-5 py-3.5 hover:bg-zinc-50 dark:hover:bg-white/[0.02]">
                  <StatusDot online={d.online} />
                  <div className="min-w-0 flex-1">
                    <div className="truncate text-sm font-medium">{d.name}</div>
                    <div className="muted text-xs">{d.online ? `${d.ssid || 'Wi-Fi'} · ${d.rssi ?? '–'} dBm` : `offline · last seen ${timeAgo(d.lastSeen)}`}</div>
                  </div>
                  <span className="muted text-xs tabular-nums">{d.channels.filter(c => (c.kind || 'relay') === 'relay' && c.state === 'ON').length}/{d.channels.filter(c => (c.kind || 'relay') === 'relay').length} on</span>
                </Link>
              </li>
            ))}
          </ul>
        </section>
        <section className="card lg:col-span-3">
          <h2 className="flex items-center justify-between border-b border-zinc-200 px-5 py-4 text-sm font-semibold dark:border-white/[0.07]">
            Recent activity <Link to="/activity" className="text-xs font-normal text-emerald-500">View all</Link>
          </h2>
          <ul className="divide-y divide-zinc-100 dark:divide-white/[0.05]">
            {events.slice(0, 10).map(e => <EventRow key={e.id} e={e} />)}
            {events.length === 0 && <li className="muted px-5 py-6 text-sm">No activity yet.</li>}
          </ul>
        </section>
      </div>
    </>
  )
}
