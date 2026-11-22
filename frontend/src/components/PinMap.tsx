import { useEffect, useState } from 'react'
import { api, type Channel, type ChannelKind, type GpioPin } from '../api'

// ---------- shared GPIO helpers ----------

export const KINDS: { value: ChannelKind; label: string; hint: string }[] = [
  { value: 'relay', label: 'Relay / output', hint: 'Relay, SSR, LED, buzzer, MOSFET – switch ON/OFF' },
  { value: 'input', label: 'Digital input', hint: 'Button, PIR motion, door/reed, IR, float switch' },
  { value: 'analog', label: 'Analog sensor', hint: 'Potentiometer, LDR, soil moisture, gas (0–4095)' },
]
export const kindLabel = (k: ChannelKind) => KINDS.find(x => x.value === k)?.label ?? k

export function pinAllows(p: GpioPin | undefined, k: ChannelKind) {
  if (!p) return false
  return k === 'relay' ? p.out : k === 'input' ? p.in : p.adc
}
export function defaultKind(p: GpioPin): ChannelKind | null {
  return p.out ? 'relay' : p.in ? 'input' : p.adc ? 'analog' : null
}

let cache: { pins: GpioPin[]; max: number } | null = null
export function useGpio() {
  const [v, setV] = useState(cache)
  useEffect(() => {
    if (cache) return
    api('GET', '/api/system').then(s => { cache = { pins: s.gpio || [], max: s.maxChannels || 24 }; setV(cache) }).catch(() => {})
  }, [])
  return { pins: v?.pins ?? [], max: v?.max ?? 24, byGpio: (g: number) => v?.pins.find(p => p.gpio === g) }
}

// ---------- ESP32 DevKitC (38-pin) board drawing ----------

type Hdr = number | string
// physical header order, top (antenna) to bottom (USB)
const LEFT: Hdr[] = ['3V3', 'EN', 36, 39, 34, 35, 32, 33, 25, 26, 27, 14, 12, 'GND', 13, 9, 10, 11, '5V']
const RIGHT: Hdr[] = ['GND', 23, 22, 1, 3, 21, 'GND', 19, 18, 5, 17, 16, 4, 0, 2, 15, 8, 7, 6]

const KIND_STYLE: Record<ChannelKind, string> = {
  relay: 'bg-emerald-500 text-white border-emerald-500',
  input: 'bg-sky-500 text-white border-sky-500',
  analog: 'bg-violet-500 text-white border-violet-500',
}

export interface Assigned { kind: ChannelKind; label: string; id?: number }

export function PinMap({ pins, assigned, selected, onPick, forKind }: {
  pins: GpioPin[]
  assigned: Record<number, Assigned>
  selected?: number | null
  onPick?: (p: GpioPin) => void
  /** dim pins that cannot host this kind */
  forKind?: ChannelKind
}) {
  const by = (g: number) => pins.find(p => p.gpio === g)

  const cell = (h: Hdr, side: 'l' | 'r', i: number) => {
    if (typeof h === 'string') {
      return (
        <div key={side + i} className={`flex h-7 items-center gap-1.5 ${side === 'l' ? 'flex-row-reverse' : ''}`}>
          <span className="size-3 shrink-0 rounded-full border-2 border-zinc-400/60 bg-zinc-300 dark:bg-zinc-600" />
          <span className="muted text-[10px] font-medium">{h}</span>
        </div>
      )
    }
    const p = by(h)
    const a = assigned[h]
    const blocked = !p || p.level === 'blocked'
    const fits = forKind ? pinAllows(p, forKind) : true
    const disabled = !onPick || blocked || (!a && !fits)
    const sel = selected === h
    const tone = a ? KIND_STYLE[a.kind]
      : blocked ? 'border-zinc-300 bg-zinc-100 text-zinc-400 line-through dark:border-white/10 dark:bg-white/[0.03] dark:text-zinc-600'
      : p.level === 'caution' ? 'border-amber-400 bg-amber-50 text-amber-800 dark:bg-amber-500/10 dark:text-amber-300'
      : p.level === 'input-only' ? 'border-dashed border-sky-400 bg-white text-sky-700 dark:bg-transparent dark:text-sky-300'
      : 'border-zinc-300 bg-white text-zinc-700 dark:border-white/20 dark:bg-white/[0.04] dark:text-zinc-200'
    const title = `GPIO ${h}${p?.name && p.name !== `IO${h}` ? ` (${p.name})` : ''}` +
      (a ? ` – ${a.label} · ${kindLabel(a.kind)}` : '') + (p?.note ? ` – ${p.note}` : '')
    return (
      <button key={side + i} type="button" disabled={disabled} title={title} aria-label={title} aria-pressed={sel}
        onClick={() => p && onPick?.(p)}
        className={`flex h-7 min-w-0 items-center gap-1.5 text-left ${side === 'l' ? 'flex-row-reverse text-right' : ''} ${disabled && !a ? 'cursor-not-allowed' : ''} ${!fits && !a && !blocked ? 'opacity-35' : ''}`}>
        <span className={`size-3 shrink-0 rounded-full border-2 ${a ? KIND_STYLE[a.kind] : blocked ? 'border-zinc-300 bg-zinc-200 dark:border-white/10 dark:bg-zinc-700' : 'border-amber-300 bg-amber-200/70 dark:border-amber-500/40 dark:bg-amber-500/30'}`} />
        <span className={`flex h-6 min-w-0 items-center gap-1 truncate rounded-md border px-1.5 text-[11px] font-medium tabular-nums transition ${tone} ${sel ? 'ring-2 ring-zinc-900 ring-offset-1 dark:ring-white dark:ring-offset-zinc-900' : ''} ${!disabled ? 'hover:-translate-y-px hover:shadow-sm' : ''}`}>
          <span className="shrink-0">{h}</span>
          {a && <span className="truncate font-normal opacity-90">{a.label}</span>}
        </span>
      </button>
    )
  }

  return (
    <div>
      <div className="mx-auto grid max-w-xl grid-cols-[minmax(0,1fr)_72px_minmax(0,1fr)] gap-2 sm:grid-cols-[minmax(0,1fr)_112px_minmax(0,1fr)]">
        <div className="flex min-w-0 flex-col py-1">{LEFT.map((h, i) => cell(h, 'l', i))}</div>
        {/* board */}
        <div className="relative flex flex-col items-center rounded-xl bg-zinc-800 px-1.5 pb-3 pt-2 shadow-inner dark:bg-zinc-950" aria-hidden>
          <div className="w-full rounded-md bg-zinc-600 p-1">
            <div className="h-6 rounded-sm border border-zinc-500 bg-[repeating-linear-gradient(90deg,transparent_0_5px,rgba(255,255,255,.18)_5px_7px)]" />
            <div className="mt-1 grid h-20 place-items-center rounded-sm bg-zinc-300 text-center text-[9px] font-semibold leading-tight text-zinc-600 sm:text-[10px]">ESP32<br />WROOM-32</div>
          </div>
          <div className="flex-1" />
          <div className="mb-2 flex w-full justify-between px-1 text-[8px] text-zinc-400"><span>EN</span><span>BOOT</span></div>
          <div className="h-5 w-10 rounded-sm border border-zinc-400 bg-zinc-500" />
          <div className="mt-1 text-[8px] text-zinc-400">USB</div>
        </div>
        <div className="flex min-w-0 flex-col py-1">{RIGHT.map((h, i) => cell(h, 'r', i))}</div>
      </div>
      <div className="muted mt-4 flex flex-wrap justify-center gap-x-4 gap-y-1.5 text-[11px]">
        <Legend c="bg-emerald-500" t="Relay / output" /><Legend c="bg-sky-500" t="Digital input" /><Legend c="bg-violet-500" t="Analog sensor" />
        <Legend c="border border-zinc-300 bg-white dark:bg-white/10" t="Free" /><Legend c="border border-amber-400 bg-amber-50" t="Free – boot caution" />
        <Legend c="border border-dashed border-sky-400" t="Input only" /><Legend c="bg-zinc-300 dark:bg-zinc-700" t="Reserved" />
      </div>
    </div>
  )
}

function Legend({ c, t }: { c: string; t: string }) {
  return <span className="flex items-center gap-1.5"><span className={`inline-block size-3 rounded ${c}`} />{t}</span>
}

export function assignedFrom(chs: Pick<Channel, 'gpio' | 'kind' | 'label' | 'id'>[]): Record<number, Assigned> {
  return Object.fromEntries(chs.map(c => [c.gpio, { kind: c.kind || 'relay', label: c.label, id: c.id }]))
}

/** One-line description of a pin for forms. */
export function PinNote({ p }: { p?: GpioPin }) {
  if (!p?.note) return null
  return <p className={`mt-1 text-[11px] ${p.level === 'caution' ? 'text-amber-600 dark:text-amber-400' : 'muted'}`}>GPIO {p.gpio}: {p.note}</p>
}
