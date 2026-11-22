import { useEffect, type ReactNode } from 'react'
import {
  X, Power, Lightbulb, Fan, Plug, Tv, AirVent, Droplets, Flame, Lock, Speaker, Waves, Refrigerator,
  WashingMachine, Lamp, Sun, Router, Bell, Zap, Cpu, CheckCircle2, AlertTriangle, Info,
} from 'lucide-react'
import { useStore } from '../store'

export const ICONS: Record<string, typeof Power> = {
  power: Power, bulb: Lightbulb, lamp: Lamp, fan: Fan, plug: Plug, tv: Tv, ac: AirVent, pump: Droplets,
  heater: Flame, lock: Lock, speaker: Speaker, waves: Waves, fridge: Refrigerator, washer: WashingMachine,
  sun: Sun, router: Router, bell: Bell, zap: Zap, chip: Cpu,
}

export const COLORS: Record<string, { on: string; ring: string; dot: string }> = {
  emerald: { on: 'bg-emerald-500 text-emerald-950', ring: 'ring-emerald-500/40', dot: 'bg-emerald-500' },
  sky: { on: 'bg-sky-400 text-sky-950', ring: 'ring-sky-400/40', dot: 'bg-sky-400' },
  amber: { on: 'bg-amber-400 text-amber-950', ring: 'ring-amber-400/40', dot: 'bg-amber-400' },
  rose: { on: 'bg-rose-500 text-white', ring: 'ring-rose-500/40', dot: 'bg-rose-500' },
  violet: { on: 'bg-violet-500 text-white', ring: 'ring-violet-500/40', dot: 'bg-violet-500' },
  lime: { on: 'bg-lime-400 text-lime-950', ring: 'ring-lime-400/40', dot: 'bg-lime-400' },
  orange: { on: 'bg-orange-500 text-white', ring: 'ring-orange-500/40', dot: 'bg-orange-500' },
  slate: { on: 'bg-zinc-200 text-zinc-900', ring: 'ring-zinc-300/40', dot: 'bg-zinc-300' },
}

export function Modal({ open, onClose, title, children, wide }: { open: boolean; onClose: () => void; title: string; children: ReactNode; wide?: boolean }) {
  useEffect(() => {
    if (!open) return
    const h = (e: KeyboardEvent) => e.key === 'Escape' && onClose()
    window.addEventListener('keydown', h)
    return () => window.removeEventListener('keydown', h)
  }, [open, onClose])
  if (!open) return null
  return (
    <div className="fixed inset-0 z-50 flex items-end sm:items-center justify-center bg-black/50 backdrop-blur-sm p-0 sm:p-4" onMouseDown={onClose}>
      <div role="dialog" aria-modal="true" aria-label={title}
        className={`card w-full ${wide ? 'sm:max-w-2xl' : 'sm:max-w-md'} max-h-[92vh] overflow-y-auto rounded-b-none sm:rounded-2xl`}
        onMouseDown={e => e.stopPropagation()}>
        <div className="sticky top-0 z-10 flex items-center justify-between border-b border-zinc-200 dark:border-white/[0.07] bg-inherit px-5 py-4">
          <h2 className="font-semibold">{title}</h2>
          <button className="rounded-lg p-1.5 hover:bg-zinc-100 dark:hover:bg-white/10" onClick={onClose} aria-label="Close"><X size={18} /></button>
        </div>
        <div className="p-5">{children}</div>
      </div>
    </div>
  )
}

export function StatusDot({ online }: { online: boolean }) {
  return <span className={`inline-block size-2 rounded-full ${online ? 'bg-emerald-500 live-dot' : 'bg-zinc-400 dark:bg-zinc-600'}`} />
}

export function Pill({ tone, children }: { tone: 'ok' | 'warn' | 'err' | 'off'; children: ReactNode }) {
  const c = {
    ok: 'bg-emerald-500/10 text-emerald-700 dark:text-emerald-400',
    warn: 'bg-amber-500/10 text-amber-700 dark:text-amber-400',
    err: 'bg-rose-500/10 text-rose-700 dark:text-rose-400',
    off: 'bg-zinc-500/10 text-zinc-600 dark:text-zinc-400',
  }[tone]
  return <span className={`inline-flex items-center gap-1.5 rounded-full px-2.5 py-0.5 text-xs font-medium ${c}`}>{children}</span>
}

export function Toasts() {
  const { toasts } = useStore()
  return (
    <div className="pointer-events-none fixed bottom-4 right-4 left-4 sm:left-auto z-[60] flex flex-col gap-2 sm:w-96" aria-live="polite">
      {toasts.map(t => {
        const I = t.kind === 'ok' ? CheckCircle2 : t.kind === 'err' ? AlertTriangle : Info
        return (
          <div key={t.id} className="card pointer-events-auto flex items-start gap-3 px-4 py-3 text-sm shadow-lg">
            <I size={18} className={t.kind === 'ok' ? 'text-emerald-500' : t.kind === 'err' ? 'text-rose-500' : 'text-sky-500'} />
            <span>{t.text}</span>
          </div>
        )
      })}
    </div>
  )
}

export function Empty({ icon: I, title, text, action }: { icon: typeof Power; title: string; text: string; action?: ReactNode }) {
  return (
    <div className="card flex flex-col items-center px-6 py-14 text-center">
      <div className="mb-4 grid size-12 place-items-center rounded-2xl bg-emerald-500/10 text-emerald-500"><I size={22} /></div>
      <h3 className="font-semibold">{title}</h3>
      <p className="muted mt-1 max-w-sm text-sm">{text}</p>
      {action && <div className="mt-5">{action}</div>}
    </div>
  )
}

export function PageHeader({ title, sub, actions }: { title: string; sub?: string; actions?: ReactNode }) {
  return (
    <div className="mb-6 flex flex-wrap items-end justify-between gap-3">
      <div>
        <h1 className="text-2xl font-semibold tracking-tight">{title}</h1>
        {sub && <p className="muted mt-1 text-sm">{sub}</p>}
      </div>
      {actions && <div className="flex flex-wrap gap-2">{actions}</div>}
    </div>
  )
}
