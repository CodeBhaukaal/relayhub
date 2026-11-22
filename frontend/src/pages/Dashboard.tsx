import { useCallback, useEffect, useMemo, useState } from 'react'
import { DndContext, PointerSensor, KeyboardSensor, TouchSensor, closestCenter, useSensor, useSensors, type DragEndEvent } from '@dnd-kit/core'
import { SortableContext, arrayMove, rectSortingStrategy, sortableKeyboardCoordinates, useSortable } from '@dnd-kit/sortable'
import { CSS } from '@dnd-kit/utilities'
import { Plus, Pencil, Check, GripVertical, Copy, Trash2, LayoutGrid, Loader2, WifiOff, AlertTriangle, Link2Off, Maximize2 } from 'lucide-react'
import { api, ApiError, type Widget, type Device } from '../api'
import { useStore } from '../store'
import { COLORS, ICONS, Empty, Modal, PageHeader } from '../components/ui'

type Pending = Record<number, 'pending' | 'timeout' | 'error' | undefined>

export default function Dashboard() {
  const { devices, toast } = useStore()
  const [dashId, setDashId] = useState<number | null>(null)
  const [widgets, setWidgets] = useState<Widget[]>([])
  const [loading, setLoading] = useState(true)
  const [edit, setEdit] = useState(false)
  const [group, setGroup] = useState('All')
  const [editing, setEditing] = useState<Partial<Widget> | null>(null)
  const [pending, setPending] = useState<Pending>({})

  useEffect(() => {
    (async () => {
      try {
        const ds = await api<{ id: number }[]>('GET', '/api/dashboards')
        if (ds[0]) {
          setDashId(ds[0].id)
          const d = await api<{ widgets: Widget[] }>('GET', `/api/dashboards/${ds[0].id}`)
          setWidgets(d.widgets)
        }
      } finally { setLoading(false) }
    })()
  }, [])

  const groups = useMemo(() => ['All', ...Array.from(new Set(widgets.map(w => w.group).filter(Boolean)))], [widgets])
  const visible = group === 'All' ? widgets : widgets.filter(w => w.group === group)

  const sensors = useSensors(
    useSensor(PointerSensor, { activationConstraint: { distance: 6 } }),
    useSensor(TouchSensor, { activationConstraint: { delay: 180, tolerance: 6 } }),
    useSensor(KeyboardSensor, { coordinateGetter: sortableKeyboardCoordinates }),
  )

  const saveLayout = useCallback(async (list: Widget[]) => {
    if (!dashId) return
    try { await api('PUT', `/api/dashboards/${dashId}/layout`, list.map(w => ({ id: w.id, width: w.width, height: w.height }))) }
    catch (e: any) { toast('err', 'Layout not saved: ' + e.message) }
  }, [dashId, toast])

  const onDragEnd = (e: DragEndEvent) => {
    if (!e.over || e.active.id === e.over.id) return
    const from = widgets.findIndex(w => w.id === e.active.id), to = widgets.findIndex(w => w.id === e.over!.id)
    const next = arrayMove(widgets, from, to)
    setWidgets(next); saveLayout(next)
  }

  const resize = (w: Widget) => {
    const next = widgets.map(x => x.id === w.id ? { ...x, width: x.width === 2 ? 1 : 2 } : x)
    setWidgets(next); saveLayout(next)
  }

  const toggle = async (w: Widget, dev: Device | undefined) => {
    if (!w.deviceId || !w.channelId || !dev) return
    const ch = dev.channels.find(c => c.id === w.channelId)
    const momentary = w.widgetType === 'momentary'
    const want = momentary ? 'ON' : ch?.state === 'ON' ? 'OFF' : 'ON'
    setPending(p => ({ ...p, [w.id]: 'pending' }))
    try {
      await api('POST', `/api/devices/${w.deviceId}/channels/${w.channelId}/commands`, { state: want, autoOffSec: want === 'ON' ? w.autoOffSec : 0 })
      setPending(p => ({ ...p, [w.id]: undefined }))
    } catch (e) {
      const err = e as ApiError
      setPending(p => ({ ...p, [w.id]: err.status === 504 ? 'timeout' : 'error' }))
      toast('err', `${w.title}: ${err.message}`)
      setTimeout(() => setPending(p => ({ ...p, [w.id]: undefined })), 6000)
    }
  }

  const saveWidget = async (w: Partial<Widget>) => {
    if (!dashId) return
    const body = { title: w.title, icon: w.icon, group: w.group, color: w.color, width: w.width, height: w.height,
      widgetType: w.widgetType, autoOffSec: Number(w.autoOffSec) || 0, deviceId: w.deviceId || null, channelId: w.deviceId ? w.channelId : null }
    try {
      if (w.id) {
        const r = await api<Widget>('PATCH', `/api/dashboards/${dashId}/widgets/${w.id}`, body)
        setWidgets(ws => ws.map(x => x.id === r.id ? r : x))
      } else {
        const r = await api<Widget>('POST', `/api/dashboards/${dashId}/widgets`, body)
        setWidgets(ws => [...ws, r])
      }
      setEditing(null); toast('ok', 'Switch saved')
    } catch (e: any) { toast('err', e.message) }
  }

  const duplicate = async (w: Widget) => {
    if (!dashId) return
    const { id: _id, sortOrder: _s, ...rest } = w
    try { const r = await api<Widget>('POST', `/api/dashboards/${dashId}/widgets`, { ...rest, title: (w.title + ' copy').slice(0, 40) }); setWidgets(ws => [...ws, r]) }
    catch (e: any) { toast('err', e.message) }
  }

  const remove = async (w: Widget) => {
    if (!dashId || !confirm(`Delete switch "${w.title}"? The physical relay is not affected.`)) return
    await api('DELETE', `/api/dashboards/${dashId}/widgets/${w.id}`)
    setWidgets(ws => ws.filter(x => x.id !== w.id))
  }

  if (loading) return <div className="grid h-64 place-items-center"><Loader2 className="animate-spin text-emerald-500" /></div>

  return (
    <>
      <PageHeader title="Dashboard" sub={edit ? 'Drag to reorder · tap the pencil to rename or remap' : 'State shown is what the device reported — not what was requested.'}
        actions={<>
          {edit && <button className="btn-ghost" onClick={() => setEditing({ title: '', icon: 'bulb', color: 'emerald', width: 1, height: 1, widgetType: 'toggle', autoOffSec: 0, group: group !== 'All' ? group : '' })}><Plus size={16} />Add switch</button>}
          <button className={edit ? 'btn-primary' : 'btn-ghost'} onClick={() => setEdit(!edit)}>{edit ? <><Check size={16} />Done</> : <><Pencil size={16} />Edit layout</>}</button>
        </>} />

      {groups.length > 2 && (
        <div className="mb-5 flex gap-2 overflow-x-auto pb-1" role="tablist">
          {groups.map(g => (
            <button key={g} role="tab" aria-selected={group === g} onClick={() => setGroup(g)}
              className={`h-9 shrink-0 rounded-full px-4 text-sm font-medium transition ${group === g ? 'bg-zinc-900 text-white dark:bg-white dark:text-zinc-900' : 'bg-white text-zinc-600 border border-zinc-200 dark:bg-white/[0.04] dark:border-white/10 dark:text-zinc-300'}`}>{g}</button>
          ))}
        </div>
      )}

      {widgets.length === 0 ? (
        <Empty icon={LayoutGrid} title="No switches yet" text="Create switch widgets and map each one to a device relay channel. You can have more widgets than relays."
          action={<button className="btn-primary" onClick={() => { setEdit(true); setEditing({ title: '', icon: 'bulb', color: 'emerald', width: 1, height: 1, widgetType: 'toggle', autoOffSec: 0, group: '' }) }}><Plus size={16} />Add first switch</button>} />
      ) : (
        <DndContext sensors={sensors} collisionDetection={closestCenter} onDragEnd={onDragEnd}>
          <SortableContext items={visible.map(w => w.id)} strategy={rectSortingStrategy} disabled={!edit}>
            <div className="grid grid-cols-2 gap-3 sm:grid-cols-3 lg:grid-cols-4 xl:grid-cols-5 sm:gap-4">
              {visible.map(w => (
                <SwitchCard key={w.id} w={w} dev={devices.find(d => d.id === w.deviceId)} edit={edit} pending={pending[w.id]}
                  shared={widgets.filter(x => x.deviceId && x.deviceId === w.deviceId && x.channelId === w.channelId).length > 1}
                  onToggle={toggle} onEdit={() => setEditing(w)} onDup={() => duplicate(w)} onDel={() => remove(w)} onResize={() => resize(w)} />
              ))}
            </div>
          </SortableContext>
        </DndContext>
      )}

      <WidgetEditor value={editing} onClose={() => setEditing(null)} onSave={saveWidget} devices={devices} widgets={widgets} groups={groups.slice(1)} />
    </>
  )
}

function SwitchCard({ w, dev, edit, pending, shared, onToggle, onEdit, onDup, onDel, onResize }: {
  w: Widget; dev?: Device; edit: boolean; pending?: string; shared: boolean
  onToggle: (w: Widget, d?: Device) => void; onEdit: () => void; onDup: () => void; onDel: () => void; onResize: () => void
}) {
  const { attributes, listeners, setNodeRef, transform, transition, isDragging } = useSortable({ id: w.id, disabled: !edit })
  const ch = dev?.channels.find(c => c.id === w.channelId)
  const unmapped = !w.deviceId || !ch
  const offline = !!dev && !dev.online
  const on = ch?.state === 'ON'
  const unknown = ch && ch.state === 'UNKNOWN'
  const I = ICONS[w.icon] || ICONS.power
  const col = COLORS[w.color] || COLORS.emerald
  const sensor = !!ch && (ch.kind || 'relay') !== 'relay'
  const analog = ch?.kind === 'analog'
  const disabled = edit || unmapped || offline || pending === 'pending' || sensor
  const status = sensor && !offline ? (unknown ? 'No data yet' : analog ? `${ch!.state} · ${Math.round(Number(ch!.state) / 40.95)}%` : on ? 'Active' : 'Idle')
    : unmapped ? 'Not mapped' : offline ? 'Device offline' : pending === 'pending' ? 'Waiting for device…'
    : pending === 'timeout' ? 'No ack – state unknown' : pending === 'error' ? 'Command failed' : unknown ? 'State unknown' : on ? 'On' : 'Off'

  return (
    <div ref={setNodeRef} style={{ transform: CSS.Transform.toString(transform), transition }}
      className={`${w.width === 2 ? 'col-span-2' : ''} ${isDragging ? 'z-10 opacity-80' : ''} relative`}>
      <button type="button" disabled={disabled} onClick={() => onToggle(w, dev)}
        aria-pressed={on} aria-label={`${w.title}: ${status}`}
        className={`card group relative flex h-full min-h-[136px] w-full flex-col justify-between p-4 text-left transition
          ${on && !offline ? 'ring-2 ' + col.ring : ''} ${!disabled ? 'hover:-translate-y-0.5 hover:shadow-md active:scale-[0.98]' : ''}
          ${offline || unmapped ? 'opacity-60' : ''} ${edit ? 'cursor-default ring-1 ring-dashed ring-zinc-300 dark:ring-white/20' : ''}`}>
        <div className="flex items-start justify-between">
          <div className={`grid size-11 place-items-center rounded-2xl transition ${on && !offline ? col.on : 'bg-zinc-100 text-zinc-500 dark:bg-white/[0.06] dark:text-zinc-400'}`}>
            {pending === 'pending' ? <Loader2 size={20} className="animate-spin" /> : <I size={20} />}
          </div>
          {!edit && analog && !offline && !unknown && (
            <span className="text-2xl font-semibold tabular-nums">{Math.round(Number(ch!.state) / 40.95)}<span className="muted text-sm">%</span></span>
          )}
          {!edit && sensor && !analog && <span className={`mt-1 size-3 rounded-full ${on && !offline ? col.dot : 'bg-zinc-300 dark:bg-white/15'}`} />}
          {!edit && !sensor && (
            <span className={`relative inline-flex h-6 w-10 shrink-0 items-center rounded-full transition ${on && !offline ? col.dot : 'bg-zinc-300 dark:bg-white/15'}`}>
              <span className={`absolute size-5 rounded-full bg-white shadow transition-all ${on ? 'left-[18px]' : 'left-0.5'}`} />
            </span>
          )}
        </div>
        <div className="mt-4 min-w-0">
          <div className="truncate font-medium">{w.title}</div>
          <div className={`mt-0.5 flex items-center gap-1 text-xs ${pending === 'timeout' || pending === 'error' ? 'text-amber-500' : 'muted'}`}>
            {offline && <WifiOff size={12} />}{unmapped && <Link2Off size={12} />}{(pending === 'timeout' || pending === 'error') && <AlertTriangle size={12} />}
            <span className="truncate">{status}{w.widgetType === 'momentary' ? ' · momentary' : w.autoOffSec ? ` · auto-off ${w.autoOffSec}s` : ''}</span>
          </div>
          {edit && <div className="muted mt-1 truncate text-[11px]">{dev ? `${dev.name} · ch ${w.channelId}` : 'unmapped'}{shared ? ' · shared' : ''}</div>}
        </div>
      </button>
      {edit && (
        <div className="absolute right-2 top-2 flex gap-1">
          <button className="rounded-lg bg-white/90 p-1.5 shadow-sm dark:bg-zinc-800" onClick={onEdit} aria-label="Edit"><Pencil size={14} /></button>
          <button className="rounded-lg bg-white/90 p-1.5 shadow-sm dark:bg-zinc-800" onClick={onResize} aria-label="Toggle width"><Maximize2 size={14} /></button>
          <button className="rounded-lg bg-white/90 p-1.5 shadow-sm dark:bg-zinc-800" onClick={onDup} aria-label="Duplicate"><Copy size={14} /></button>
          <button className="rounded-lg bg-white/90 p-1.5 text-rose-500 shadow-sm dark:bg-zinc-800" onClick={onDel} aria-label="Delete"><Trash2 size={14} /></button>
          <button className="cursor-grab touch-none rounded-lg bg-white/90 p-1.5 shadow-sm active:cursor-grabbing dark:bg-zinc-800" {...attributes} {...listeners} aria-label="Drag to reorder"><GripVertical size={14} /></button>
        </div>
      )}
    </div>
  )
}

function WidgetEditor({ value, onClose, onSave, devices, widgets, groups }: {
  value: Partial<Widget> | null; onClose: () => void; onSave: (w: Partial<Widget>) => void; devices: Device[]; widgets: Widget[]; groups: string[]
}) {
  const [w, setW] = useState<Partial<Widget>>({})
  useEffect(() => { if (value) setW(value) }, [value])
  const dev = devices.find(d => d.id === w.deviceId)
  const sharedWith = w.deviceId && w.channelId ? widgets.filter(x => x.id !== w.id && x.deviceId === w.deviceId && x.channelId === w.channelId) : []
  const set = (p: Partial<Widget>) => setW(x => ({ ...x, ...p }))
  return (
    <Modal open={!!value} onClose={onClose} title={w.id ? 'Edit switch' : 'New switch'} wide>
      <form onSubmit={e => { e.preventDefault(); onSave(w) }} className="grid gap-4 sm:grid-cols-2">
        <div className="sm:col-span-2">
          <label className="label">Label</label>
          <input className="input" required maxLength={40} value={w.title || ''} onChange={e => set({ title: e.target.value })} placeholder="e.g. Living room light" autoFocus />
        </div>
        <div>
          <label className="label">Device</label>
          <select className="input" value={w.deviceId || ''} onChange={e => set({ deviceId: e.target.value || null, channelId: devices.find(d => d.id === e.target.value)?.channels[0]?.id ?? null })}>
            <option value="">— not mapped —</option>
            {devices.map(d => <option key={d.id} value={d.id}>{d.name}{d.online ? '' : ' (offline)'}</option>)}
          </select>
        </div>
        <div>
          <label className="label">Relay channel</label>
          <select className="input" disabled={!dev} value={w.channelId ?? ''} onChange={e => set({ channelId: Number(e.target.value) })}>
            {dev?.channels.map(c => {
              const used = widgets.filter(x => x.id !== w.id && x.deviceId === dev.id && x.channelId === c.id).length
              return <option key={c.id} value={c.id}>CH{c.id} · {c.label} · GPIO{c.gpio}{c.kind && c.kind !== 'relay' ? ` · ${c.kind}` : ''}{used ? ` (used by ${used})` : ''}</option>
            })}
          </select>
        </div>
        {sharedWith.length > 0 && (
          <p className="sm:col-span-2 flex gap-2 rounded-xl bg-amber-500/10 p-3 text-sm text-amber-700 dark:text-amber-400">
            <AlertTriangle size={16} className="mt-0.5 shrink-0" />
            This relay is already controlled by “{sharedWith.map(s => s.title).join('”, “')}”. Both switches will show and change the same physical relay.
          </p>
        )}
        <div>
          <label className="label">Room / group</label>
          <input className="input" list="groups" maxLength={30} value={w.group || ''} onChange={e => set({ group: e.target.value })} placeholder="e.g. Kitchen" />
          <datalist id="groups">{groups.map(g => <option key={g} value={g} />)}</datalist>
        </div>
        <div>
          <label className="label">Behaviour</label>
          <select className="input" value={w.widgetType} onChange={e => set({ widgetType: e.target.value as Widget['widgetType'] })}>
            <option value="toggle">Toggle (on/off)</option>
            <option value="momentary">Momentary pulse (auto-off)</option>
          </select>
        </div>
        <div>
          <label className="label">{w.widgetType === 'momentary' ? 'Pulse length (s)' : 'Auto-off after (s, 0 = never)'}</label>
          <input className="input" type="number" min={w.widgetType === 'momentary' ? 1 : 0} max={86400} value={w.autoOffSec ?? 0} onChange={e => set({ autoOffSec: Number(e.target.value) })} />
          <p className="muted mt-1 text-[11px]">Timer runs on the ESP32, so it works even if the connection drops.</p>
        </div>
        <div>
          <label className="label">Width</label>
          <select className="input" value={w.width} onChange={e => set({ width: Number(e.target.value) })}>
            <option value={1}>Normal</option><option value={2}>Wide</option>
          </select>
        </div>
        <div className="sm:col-span-2">
          <label className="label">Icon</label>
          <div className="flex flex-wrap gap-2">
            {Object.entries(ICONS).map(([k, I]) => (
              <button type="button" key={k} onClick={() => set({ icon: k })} aria-label={k} aria-pressed={w.icon === k}
                className={`grid size-10 place-items-center rounded-xl border transition ${w.icon === k ? 'border-emerald-500 bg-emerald-500/10 text-emerald-500' : 'border-zinc-200 dark:border-white/10'}`}><I size={18} /></button>
            ))}
          </div>
        </div>
        <div className="sm:col-span-2">
          <label className="label">Accent colour</label>
          <div className="flex gap-2">
            {Object.entries(COLORS).map(([k, c]) => (
              <button type="button" key={k} onClick={() => set({ color: k })} aria-label={k} aria-pressed={w.color === k}
                className={`size-8 rounded-full ${c.dot} ${w.color === k ? 'ring-2 ring-offset-2 ring-zinc-900 dark:ring-white dark:ring-offset-[#171a21]' : ''}`} />
            ))}
          </div>
        </div>
        <div className="sm:col-span-2 flex justify-end gap-2 pt-2">
          <button type="button" className="btn-ghost" onClick={onClose}>Cancel</button>
          <button className="btn-primary">Save switch</button>
        </div>
      </form>
    </Modal>
  )
}
