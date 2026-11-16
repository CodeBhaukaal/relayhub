import { useState } from 'react'
import { Link } from 'react-router-dom'
import { Cpu, Plus, ChevronRight, Copy, KeyRound } from 'lucide-react'
import { api, timeAgo, type Device } from '../api'
import { useStore } from '../store'
import { Empty, Modal, PageHeader, Pill, StatusDot } from '../components/ui'

export interface Creds { mqttUsername: string; mqttPassword: string; broker?: string }

export function CredsBox({ c, onClose }: { c: Creds | null; onClose: () => void }) {
  const { toast } = useStore()
  const copy = (t: string) => navigator.clipboard?.writeText(t).then(() => toast('ok', 'Copied'))
  return (
    <Modal open={!!c} onClose={onClose} title="Device credentials — shown once">
      {c && <div className="space-y-4 text-sm">
        <p className="muted">Enter these in the device setup portal (Wi-Fi <b>RelayHub-XXXX</b> → http://192.168.4.1). RelayHub does not store this password; if lost, rotate it.</p>
        {[['Device ID', c.mqttUsername], ['Device MQTT password', c.mqttPassword]].map(([k, v]) => (
          <div key={k}>
            <div className="label">{k}</div>
            <div className="flex gap-2"><code className="input flex items-center overflow-x-auto font-mono text-xs">{v}</code>
              <button className="btn-ghost px-3" onClick={() => copy(v)} aria-label={`Copy ${k}`}><Copy size={16} /></button></div>
          </div>
        ))}
        <button className="btn-primary w-full" onClick={onClose}>I've saved it</button>
      </div>}
    </Modal>
  )
}

export default function Devices() {
  const { devices, toast, reloadDevices } = useStore()
  const [open, setOpen] = useState(false)
  const [form, setForm] = useState({ id: '', name: '', channels: 8 })
  const [busy, setBusy] = useState(false)
  const [creds, setCreds] = useState<Creds | null>(null)

  const create = async (e: React.FormEvent) => {
    e.preventDefault(); setBusy(true)
    try {
      const r = await api<{ device: Device } & Creds>('POST', '/api/devices', { ...form, channels: Number(form.channels) })
      setOpen(false); setCreds(r); reloadDevices()
    } catch (x: any) { toast('err', x.message) } finally { setBusy(false) }
  }

  return (
    <>
      <PageHeader title="Devices" sub="ESP32 boards enrolled with your EMQX broker." actions={<button className="btn-primary" onClick={() => setOpen(true)}><Plus size={16} />Add device</button>} />
      {devices.length === 0 ? (
        <Empty icon={Cpu} title="No devices" text="Add an ESP32 to generate its unique MQTT credentials and ACL on your EMQX broker." action={<button className="btn-primary" onClick={() => setOpen(true)}><Plus size={16} />Add device</button>} />
      ) : (
        <div className="grid gap-3 md:grid-cols-2">
          {devices.map(d => (
            <Link key={d.id} to={`/devices/${d.id}`} className="card flex items-center gap-4 p-5 transition hover:-translate-y-0.5 hover:shadow-md">
              <div className="grid size-12 place-items-center rounded-2xl bg-zinc-100 dark:bg-white/[0.06]"><Cpu size={22} className={d.online ? 'text-emerald-500' : 'text-zinc-400'} /></div>
              <div className="min-w-0 flex-1">
                <div className="flex items-center gap-2"><span className="truncate font-medium">{d.name}</span><StatusDot online={d.online} /></div>
                <div className="muted mt-0.5 truncate text-xs">{d.id} · {d.model} · fw {d.firmware || '—'}</div>
                <div className="mt-2 flex flex-wrap gap-1.5">
                  {d.online ? <Pill tone="ok">Online</Pill> : <Pill tone="off">Offline · {timeAgo(d.lastSeen)}</Pill>}
                  <Pill tone="off">{d.channels.length} relays</Pill>
                  {d.online && d.rssi != null && <Pill tone={d.rssi > -67 ? 'ok' : d.rssi > -78 ? 'warn' : 'err'}>{d.rssi} dBm</Pill>}
                  {!d.hasKey && <Pill tone="warn">Not yet connected</Pill>}
                </div>
              </div>
              <ChevronRight size={18} className="muted" />
            </Link>
          ))}
        </div>
      )}

      <Modal open={open} onClose={() => setOpen(false)} title="Add ESP32 device">
        <form onSubmit={create} className="space-y-4">
          <div><label className="label">Friendly name</label><input className="input" required maxLength={60} value={form.name} onChange={e => setForm({ ...form, name: e.target.value })} placeholder="Garage relay board" /></div>
          <div><label className="label">Device ID (optional)</label><input className="input font-mono" pattern="[a-z0-9][a-z0-9-]{2,31}" value={form.id} onChange={e => setForm({ ...form, id: e.target.value.toLowerCase() })} placeholder="auto-generated" /></div>
          <div><label className="label">Relay channels on the board</label><input className="input" type="number" min={1} max={15} value={form.channels} onChange={e => setForm({ ...form, channels: Number(e.target.value) })} />
            <p className="muted mt-1 text-[11px]">Default pins: 16,17,18,19,21,22,23,25 (boot-safe). Changeable later per channel.</p></div>
          <p className="flex gap-2 rounded-xl bg-sky-500/10 p-3 text-xs text-sky-700 dark:text-sky-300"><KeyRound size={14} className="shrink-0" />A unique MQTT user + ACL limited to this device's topics is created on EMQX.</p>
          <button className="btn-primary w-full" disabled={busy}>{busy ? 'Creating…' : 'Create device'}</button>
        </form>
      </Modal>
      <CredsBox c={creds} onClose={() => setCreds(null)} />
    </>
  )
}
