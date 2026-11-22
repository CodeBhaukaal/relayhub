import { useState } from 'react'
import { Link } from 'react-router-dom'
import { Cpu, Plus, ChevronRight, Copy, KeyRound, X } from 'lucide-react'
import { api, timeAgo, type ChannelKind, type Device, type GpioPin } from '../api'
import { KINDS, PinMap, PinNote, assignedFrom, defaultKind, pinAllows, useGpio } from '../components/PinMap'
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
  const [form, setForm] = useState({ id: '', name: '' })
  const [chs, setChs] = useState<NewCh[]>([])
  const gpio = useGpio()
  const [busy, setBusy] = useState(false)
  const [creds, setCreds] = useState<Creds | null>(null)

  const create = async (e: React.FormEvent) => {
    e.preventDefault(); setBusy(true)
    try {
      if (!chs.length) throw new Error('Pick at least one GPIO pin on the board')
      const r = await api<{ device: Device } & Creds>('POST', '/api/devices', { ...form, channels: chs.map(c => ({ ...c, label: c.label.trim() })) })
      setOpen(false); setCreds(r); setChs([]); setForm({ id: '', name: '' }); reloadDevices()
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
                  <Pill tone="off">{summary(d)}</Pill>
                  {d.online && d.rssi != null && <Pill tone={d.rssi > -67 ? 'ok' : d.rssi > -78 ? 'warn' : 'err'}>{d.rssi} dBm</Pill>}
                  {!d.hasKey && <Pill tone="warn">Not yet connected</Pill>}
                </div>
              </div>
              <ChevronRight size={18} className="muted" />
            </Link>
          ))}
        </div>
      )}

      <Modal open={open} onClose={() => setOpen(false)} title="Add ESP32 device" wide>
        <form onSubmit={create} className="space-y-4">
          <div><label className="label">Friendly name</label><input className="input" required maxLength={60} value={form.name} onChange={e => setForm({ ...form, name: e.target.value })} placeholder="Garage relay board" /></div>
          <div><label className="label">Device ID (optional)</label><input className="input font-mono" pattern="[a-z0-9][a-z0-9-]{2,31}" value={form.id} onChange={e => setForm({ ...form, id: e.target.value.toLowerCase() })} placeholder="auto-generated" /></div>
          <PinPicker pins={gpio.pins} max={gpio.max} value={chs} onChange={setChs} />
          <p className="flex gap-2 rounded-xl bg-sky-500/10 p-3 text-xs text-sky-700 dark:text-sky-300"><KeyRound size={14} className="shrink-0" />A unique MQTT user + ACL limited to this device's topics is created on EMQX.</p>
          <button className="btn-primary w-full" disabled={busy}>{busy ? 'Creating…' : 'Create device'}</button>
        </form>
      </Modal>
      <CredsBox c={creds} onClose={() => setCreds(null)} />
    </>
  )
}

export interface NewCh { gpio: number; kind: ChannelKind; label: string; activeLow: boolean }

function summary(d: Device) {
  const n = (k: string) => d.channels.filter(c => (c.kind || 'relay') === k).length
  const parts = [[n('relay'), 'relay'], [n('input'), 'input'], [n('analog'), 'sensor']].filter(([c]) => c) as [number, string][]
  return parts.length ? parts.map(([c, t]) => `${c} ${t}${c > 1 ? 's' : ''}`).join(' · ') : 'no pins'
}

const DEFAULT_RELAYS = [16, 17, 18, 19, 21, 22, 23, 25]

/** Board picture + list: tap pins to use them, then set what is connected to each. */
function PinPicker({ pins, max, value, onChange }: { pins: GpioPin[]; max: number; value: NewCh[]; onChange: (v: NewCh[]) => void }) {
  const [sel, setSel] = useState<number | null>(null)
  const by = (g: number) => pins.find(p => p.gpio === g)
  const label = (k: ChannelKind, list: NewCh[]) => `${k === 'relay' ? 'Relay' : k === 'input' ? 'Input' : 'Sensor'} ${list.filter(c => c.kind === k).length + 1}`
  const pick = (p: GpioPin) => {
    if (value.some(c => c.gpio === p.gpio)) { setSel(p.gpio); return }
    const k = defaultKind(p)
    if (!k || value.length >= max) return
    onChange([...value, { gpio: p.gpio, kind: k, label: label(k, value), activeLow: true }]); setSel(p.gpio)
  }
  const upd = (g: number, patch: Partial<NewCh>) => onChange(value.map(c => c.gpio === g ? { ...c, ...patch } : c))
  const del = (g: number) => { onChange(value.filter(c => c.gpio !== g)); if (sel === g) setSel(null) }
  const defaults = () => onChange(DEFAULT_RELAYS.filter(g => !value.some(c => c.gpio === g))
    .reduce((acc, g) => [...acc, { gpio: g, kind: 'relay' as ChannelKind, label: label('relay', acc), activeLow: true }], value).slice(0, max))

  return (
    <div>
      <div className="mb-2 flex flex-wrap items-end justify-between gap-2">
        <div><div className="label mb-0">GPIO pins in use</div>
          <p className="muted text-[11px]">Tap a pin on the board to use it, then choose what is connected. {value.length}/{max} used.</p></div>
        <div className="flex gap-2">
          <button type="button" className="btn-ghost h-8 px-3 text-xs" onClick={defaults}>+ 8 default relays</button>
          {value.length > 0 && <button type="button" className="btn-ghost h-8 px-3 text-xs" onClick={() => { onChange([]); setSel(null) }}>Clear</button>}
        </div>
      </div>
      <div className="rounded-2xl border border-zinc-200 p-3 dark:border-white/[0.07]">
        <PinMap pins={pins} assigned={assignedFrom(value.map((c, i) => ({ ...c, id: i + 1 })))} selected={sel} onPick={pick} />
      </div>
      {value.length > 0 && (
        <ul className="mt-3 space-y-2">
          {value.map(c => {
            const p = by(c.gpio)
            return (
              <li key={c.gpio} className={`rounded-xl border p-2.5 ${sel === c.gpio ? 'border-zinc-900 dark:border-white/60' : 'border-zinc-200 dark:border-white/[0.07]'}`} onFocus={() => setSel(c.gpio)}>
                <div className="flex flex-wrap items-center gap-2">
                  <span className="w-14 shrink-0 font-mono text-xs font-semibold">GPIO {c.gpio}</span>
                  <select className="input h-9 w-auto flex-1 py-0 text-sm" value={c.kind} aria-label={`What is on GPIO ${c.gpio}`}
                    onChange={e => { const k = e.target.value as ChannelKind; upd(c.gpio, { kind: k, activeLow: true }) }}>
                    {KINDS.map(k => <option key={k.value} value={k.value} disabled={!pinAllows(p, k.value)}>{k.label}{!pinAllows(p, k.value) ? ' (not on this pin)' : ''}</option>)}
                  </select>
                  <input className="input h-9 min-w-0 flex-[2] py-0 text-sm" maxLength={40} value={c.label} aria-label={`Name for GPIO ${c.gpio}`} onChange={e => upd(c.gpio, { label: e.target.value })} />
                  {c.kind !== 'analog' && (
                    <select className="input h-9 w-auto py-0 text-xs" value={c.activeLow ? 'low' : 'high'} aria-label="Logic" onChange={e => upd(c.gpio, { activeLow: e.target.value === 'low' })}>
                      {c.kind === 'relay' ? <><option value="low">Active-LOW</option><option value="high">Active-HIGH</option></>
                        : <><option value="low">ON when LOW</option><option value="high">ON when HIGH</option></>}
                    </select>
                  )}
                  <button type="button" className="btn-ghost h-9 px-2" onClick={() => del(c.gpio)} aria-label={`Remove GPIO ${c.gpio}`}><X size={15} /></button>
                </div>
                <p className="muted mt-1 text-[11px]">{KINDS.find(k => k.value === c.kind)?.hint}</p>
                <PinNote p={p} />
              </li>
            )
          })}
        </ul>
      )}
    </div>
  )
}
