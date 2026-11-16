import { useEffect, useState } from 'react'
import { useNavigate, useParams } from 'react-router-dom'
import { ArrowLeft, Wifi, KeyRound, Trash2, Save, Loader2, CheckCircle2, XCircle, RotateCcw, ShieldCheck, Pencil } from 'lucide-react'
import { api, timeAgo, type Channel, type WifiOp } from '../api'
import { useStore } from '../store'
import { Modal, Pill, StatusDot } from '../components/ui'
import { CredsBox, type Creds } from './Devices'
import { EventRow } from './Activity'

export default function DeviceDetail() {
  const { id } = useParams()
  const nav = useNavigate()
  const { devices, toast, events, reloadDevices } = useStore()
  const d = devices.find(x => x.id === id)
  const [safe, setSafe] = useState<number[]>([])
  const [editCh, setEditCh] = useState<Channel | null>(null)
  const [wifi, setWifi] = useState(false)
  const [creds, setCreds] = useState<Creds | null>(null)
  const [rename, setRename] = useState<string | null>(null)
  useEffect(() => { api('GET', '/api/system').then(s => setSafe(s.safeGpio)).catch(() => {}) }, [])

  if (!d) return <div className="muted">Device not found.</div>

  const cmd = async (c: Channel, state: 'ON' | 'OFF') => {
    try { await api('POST', `/api/devices/${d.id}/channels/${c.id}/commands`, { state }) } catch (e: any) { toast('err', e.message) }
  }
  const rotate = async () => {
    if (!confirm('Generate a new MQTT password? The device stays disconnected until you enter the new one in its setup portal.')) return
    try { setCreds(await api('POST', `/api/devices/${d.id}/credentials`)) } catch (e: any) { toast('err', e.message) }
  }
  const del = async () => {
    if (!confirm(`Remove ${d.name}? Its EMQX credentials are revoked and mapped switches become unmapped.`)) return
    await api('DELETE', `/api/devices/${d.id}`); reloadDevices(); nav('/devices')
  }
  const saveName = async () => {
    try { await api('PATCH', `/api/devices/${d.id}`, { name: rename }); setRename(null); reloadDevices() } catch (e: any) { toast('err', e.message) }
  }

  return (
    <>
      <button className="muted mb-4 flex items-center gap-1 text-sm hover:text-zinc-900 dark:hover:text-white" onClick={() => nav('/devices')}><ArrowLeft size={16} />Devices</button>
      <div className="mb-6 flex flex-wrap items-start justify-between gap-3">
        <div>
          <div className="flex items-center gap-2">
            {rename === null ? <h1 className="text-2xl font-semibold tracking-tight">{d.name}</h1>
              : <input className="input w-64" value={rename} autoFocus onChange={e => setRename(e.target.value)} onKeyDown={e => e.key === 'Enter' && saveName()} />}
            {rename === null ? <button className="muted p-1" onClick={() => setRename(d.name)} aria-label="Rename"><Pencil size={15} /></button>
              : <button className="btn-primary h-9" onClick={saveName}>Save</button>}
          </div>
          <div className="muted mt-1 flex flex-wrap items-center gap-2 text-sm"><StatusDot online={d.online} />{d.online ? 'Online' : `Offline · last seen ${timeAgo(d.lastSeen)}`} · <span className="font-mono text-xs">{d.id}</span></div>
        </div>
        <div className="flex flex-wrap gap-2">
          <button className="btn-ghost" onClick={() => setWifi(true)}><Wifi size={16} />Change Wi-Fi</button>
          <button className="btn-ghost" onClick={rotate}><KeyRound size={16} />Rotate credentials</button>
          <button className="btn-danger" onClick={del}><Trash2 size={16} />Remove</button>
        </div>
      </div>

      <div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
        {[['Network', d.online ? d.ssid || '—' : '—'], ['Signal', d.online && d.rssi != null ? `${d.rssi} dBm` : '—'], ['IP address', d.online ? d.ip || '—' : '—'], ['Firmware', d.firmware || '—']].map(([k, v]) => (
          <div key={k} className="card p-4"><div className="muted text-xs">{k}</div><div className="mt-1 truncate font-medium">{v}</div></div>
        ))}
      </div>
      {!d.hasKey && <p className="mt-4 rounded-xl bg-amber-500/10 p-3 text-sm text-amber-700 dark:text-amber-400">This device has never connected. Provision it through its setup portal with the credentials shown at creation.</p>}

      <section className="card mt-6 overflow-hidden">
        <h2 className="border-b border-zinc-200 px-5 py-4 text-sm font-semibold dark:border-white/[0.07]">Relay channels</h2>
        <div className="overflow-x-auto">
          <table className="w-full text-sm">
            <thead className="muted text-left text-xs"><tr className="border-b border-zinc-100 dark:border-white/[0.05]">
              <th className="px-5 py-2.5 font-medium">Ch</th><th className="px-3 font-medium">Label</th><th className="px-3 font-medium">GPIO</th><th className="px-3 font-medium">Logic</th><th className="px-3 font-medium">Power-on</th><th className="px-3 font-medium">Reported</th><th className="px-5 text-right font-medium">Control</th>
            </tr></thead>
            <tbody>
              {d.channels.map(c => (
                <tr key={c.id} className="border-b border-zinc-100 last:border-0 dark:border-white/[0.05]">
                  <td className="px-5 py-3 tabular-nums">{c.id}</td>
                  <td className="px-3">{c.label}</td>
                  <td className="px-3 font-mono text-xs">{c.gpio}</td>
                  <td className="px-3 text-xs">{c.activeLow ? 'active-low' : 'active-high'}</td>
                  <td className="px-3 text-xs">{c.defaultPolicy}</td>
                  <td className="px-3">{c.state === 'ON' ? <Pill tone="ok">ON</Pill> : c.state === 'OFF' ? <Pill tone="off">OFF</Pill> : <Pill tone="warn">unknown</Pill>}</td>
                  <td className="px-5 py-2">
                    <div className="flex justify-end gap-1.5">
                      <button className="btn-ghost h-8 px-3 text-xs" disabled={!d.online} onClick={() => cmd(c, 'ON')}>On</button>
                      <button className="btn-ghost h-8 px-3 text-xs" disabled={!d.online} onClick={() => cmd(c, 'OFF')}>Off</button>
                      <button className="btn-ghost h-8 px-3 text-xs" onClick={() => setEditCh(c)}>Edit</button>
                    </div>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </section>

      <section className="card mt-6">
        <h2 className="border-b border-zinc-200 px-5 py-4 text-sm font-semibold dark:border-white/[0.07]">Device activity</h2>
        <ul className="divide-y divide-zinc-100 dark:divide-white/[0.05]">
          {events.filter(e => e.deviceId === d.id).slice(0, 12).map(e => <EventRow key={e.id} e={e} />)}
        </ul>
      </section>

      <ChannelEditor ch={editCh} devId={d.id} online={d.online} safe={safe} used={d.channels.filter(c => c.id !== editCh?.id).map(c => c.gpio)} onClose={() => setEditCh(null)} />
      <WifiWizard open={wifi} devId={d.id} online={d.online} hasKey={d.hasKey} current={d.ssid} onClose={() => setWifi(false)} />
      <CredsBox c={creds} onClose={() => setCreds(null)} />
    </>
  )
}

function ChannelEditor({ ch, devId, online, safe, used, onClose }: { ch: Channel | null; devId: string; online: boolean; safe: number[]; used: number[]; onClose: () => void }) {
  const { toast, reloadDevices } = useStore()
  const [c, setC] = useState<Channel | null>(null)
  const [busy, setBusy] = useState(false)
  useEffect(() => setC(ch), [ch])
  if (!c || !ch) return null
  const hw = c.gpio !== ch.gpio || c.activeLow !== ch.activeLow || c.defaultPolicy !== ch.defaultPolicy
  const save = async (e: React.FormEvent) => {
    e.preventDefault(); setBusy(true)
    try {
      await api('PUT', `/api/devices/${devId}/channels/${c.id}`, { label: c.label, gpio: c.gpio, activeLow: c.activeLow, defaultPolicy: c.defaultPolicy })
      toast('ok', hw ? 'Device confirmed new hardware config' : 'Saved'); reloadDevices(); onClose()
    } catch (x: any) { toast('err', x.message) } finally { setBusy(false) }
  }
  return (
    <Modal open onClose={onClose} title={`Channel ${c.id}`}>
      <form onSubmit={save} className="space-y-4">
        <div><label className="label">Label</label><input className="input" maxLength={40} value={c.label} onChange={e => setC({ ...c, label: e.target.value })} /></div>
        <div className="grid grid-cols-2 gap-3">
          <div><label className="label">GPIO pin</label>
            <select className="input" value={c.gpio} onChange={e => setC({ ...c, gpio: Number(e.target.value) })}>
              {safe.map(p => <option key={p} value={p} disabled={used.includes(p)}>GPIO {p}{used.includes(p) ? ' (in use)' : ''}</option>)}
            </select></div>
          <div><label className="label">Relay logic</label>
            <select className="input" value={c.activeLow ? 'low' : 'high'} onChange={e => setC({ ...c, activeLow: e.target.value === 'low' })}>
              <option value="low">Active-LOW (most boards)</option><option value="high">Active-HIGH</option>
            </select></div>
        </div>
        <div><label className="label">After power loss / reboot</label>
          <select className="input" value={c.defaultPolicy} onChange={e => setC({ ...c, defaultPolicy: e.target.value as Channel['defaultPolicy'] })}>
            <option value="off">Turn OFF (safest)</option><option value="restore">Restore last state</option><option value="on">Turn ON</option>
          </select>
          <p className="muted mt-1 text-[11px]">On loss of Wi-Fi/broker the relay keeps its current state.</p></div>
        <p className="muted text-xs">Only boot-safe output pins are offered (strapping, flash and input-only pins are blocked). Hardware changes are applied only after the device validates and acknowledges them; all relays on the board switch OFF while re-mapping.</p>
        {hw && !online && <p className="text-sm text-amber-500">Device is offline — hardware changes need it online.</p>}
        <button className="btn-primary w-full" disabled={busy || (hw && !online)}>{busy ? <><Loader2 size={16} className="animate-spin" />Waiting for device…</> : <><Save size={16} />Save</>}</button>
      </form>
    </Modal>
  )
}

const STEPS = ['sending', 'received', 'switching', 'connected']

function WifiWizard({ open, devId, online, hasKey, current, onClose }: { open: boolean; devId: string; online: boolean; hasKey: boolean; current: string; onClose: () => void }) {
  const { toast, wifiOps } = useStore()
  const [ssid, setSsid] = useState('')
  const [pass, setPass] = useState('')
  const [opId, setOpId] = useState<string | null>(null)
  const [initial, setInitial] = useState<WifiOp | null>(null)
  const [busy, setBusy] = useState(false)
  const op = (opId && wifiOps[opId]) || initial
  useEffect(() => { if (!open) { setOpId(null); setInitial(null); setPass(''); setSsid('') } }, [open])
  useEffect(() => {
    if (!opId) return
    const t = setInterval(() => api<WifiOp>('GET', `/api/devices/${devId}/wifi/operations/${opId}`).then(setInitial).catch(() => {}), 4000)
    return () => clearInterval(t)
  }, [opId, devId])

  const submit = async (e: React.FormEvent) => {
    e.preventDefault(); setBusy(true)
    try { const r = await api<WifiOp>('POST', `/api/devices/${devId}/wifi/change`, { ssid, password: pass }); setPass(''); setInitial(r); setOpId(r.operationId) }
    catch (x: any) { toast('err', x.message) } finally { setBusy(false) }
  }
  const final = op && ['connected', 'rolled_back', 'failed', 'unreachable'].includes(op.state)
  const idx = op ? STEPS.indexOf(op.state) : -1

  return (
    <Modal open={open} onClose={onClose} title="Change Wi-Fi network">
      {!op ? (
        <form onSubmit={submit} className="space-y-4">
          <p className="muted text-sm">Current network: <b className="text-zinc-900 dark:text-white">{current || '—'}</b>. The new password is encrypted for this ESP32 only (X25519 + AES-GCM) and never stored by RelayHub.</p>
          {!online && <p className="rounded-xl bg-rose-500/10 p-3 text-sm text-rose-600 dark:text-rose-400">Device is offline. An offline ESP32 cannot receive cloud commands — hold its BOOT button for 5 s to open the local setup portal instead.</p>}
          {online && !hasKey && <p className="text-sm text-amber-500">Device has not published its encryption key yet.</p>}
          <div><label className="label">New SSID (2.4 GHz)</label><input className="input" required maxLength={32} value={ssid} onChange={e => setSsid(e.target.value)} /></div>
          <div><label className="label">Password</label><input className="input" type="password" autoComplete="off" minLength={8} maxLength={63} value={pass} onChange={e => setPass(e.target.value)} placeholder="empty for open network" /></div>
          <p className="muted text-xs">If the ESP32 cannot reach the broker on the new network within ~45 s, it automatically rolls back to the current one. Phone hotspots must have 2.4 GHz / “maximise compatibility” on.</p>
          <button className="btn-primary w-full" disabled={busy || !online || !hasKey}><ShieldCheck size={16} />Send encrypted to device</button>
        </form>
      ) : (
        <div className="space-y-4">
          <ol className="space-y-3">
            {STEPS.map((s, i) => {
              const done = idx >= i || op.state === 'connected'
              const active = idx === i && !final
              return (
                <li key={s} className="flex items-center gap-3 text-sm">
                  {done && !active ? <CheckCircle2 size={18} className="text-emerald-500" /> : active ? <Loader2 size={18} className="animate-spin text-sky-500" /> : <span className="size-[18px] rounded-full border-2 border-zinc-300 dark:border-zinc-600" />}
                  <span className={done ? '' : 'muted'}>{{ sending: 'Sent to device', received: 'Device decrypted & validated', switching: 'Switching network (device briefly offline)', connected: `Reconnected via ${op.ssid}` }[s]}</span>
                </li>
              )
            })}
          </ol>
          {op.state === 'rolled_back' && <p className="flex gap-2 rounded-xl bg-amber-500/10 p-3 text-sm text-amber-700 dark:text-amber-400"><RotateCcw size={16} className="shrink-0" />Could not connect to “{op.ssid}”. Device rolled back to the previous network. {op.detail}</p>}
          {(op.state === 'failed' || op.state === 'unreachable') && <p className="flex gap-2 rounded-xl bg-rose-500/10 p-3 text-sm text-rose-600 dark:text-rose-400"><XCircle size={16} className="shrink-0" />{op.state === 'unreachable' ? 'No acknowledgement. If the device does not return, it opens its local recovery portal (RelayHub-XXXX) for 10 minutes.' : op.detail}</p>}
          {op.state === 'connected' && <p className="flex gap-2 rounded-xl bg-emerald-500/10 p-3 text-sm text-emerald-700 dark:text-emerald-400"><CheckCircle2 size={16} />Device confirmed it is connected to the broker over the new network.</p>}
          <button className="btn-ghost w-full" onClick={onClose}>{final ? 'Close' : 'Close (keeps running)'}</button>
        </div>
      )}
    </Modal>
  )
}
