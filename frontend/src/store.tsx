import { createContext, useCallback, useContext, useEffect, useRef, useState, type ReactNode } from 'react'
import { api, type Device, type EventItem, type User, type WifiOp } from './api'

interface Toast { id: number; kind: 'ok' | 'err' | 'info'; text: string }

interface Store {
  user: User | null
  setUser: (u: User | null) => void
  devices: Device[]
  reloadDevices: () => Promise<void>
  broker: boolean
  events: EventItem[]
  wifiOps: Record<string, WifiOp>
  toasts: Toast[]
  toast: (kind: Toast['kind'], text: string) => void
  theme: 'dark' | 'light'
  setTheme: (t: 'dark' | 'light') => void
}

const Ctx = createContext<Store>(null!)
export const useStore = () => useContext(Ctx)

function initialTheme(): 'dark' | 'light' {
  try {
    const t = localStorage.getItem('rh-theme')
    if (t === 'dark' || t === 'light') return t
  } catch {}
  return window.matchMedia('(prefers-color-scheme: light)').matches ? 'light' : 'dark'
}

export function StoreProvider({ children }: { children: ReactNode }) {
  const [user, setUser] = useState<User | null>(null)
  const [devices, setDevices] = useState<Device[]>([])
  const [broker, setBroker] = useState(false)
  const [events, setEvents] = useState<EventItem[]>([])
  const [wifiOps, setWifiOps] = useState<Record<string, WifiOp>>({})
  const [toasts, setToasts] = useState<Toast[]>([])
  const [theme, setThemeS] = useState(initialTheme)
  const tid = useRef(0)

  const setTheme = (t: 'dark' | 'light') => { setThemeS(t); try { localStorage.setItem('rh-theme', t) } catch {} }
  useEffect(() => { document.documentElement.classList.toggle('dark', theme === 'dark') }, [theme])

  const toast = useCallback((kind: Toast['kind'], text: string) => {
    const id = ++tid.current
    setToasts(t => [...t.slice(-3), { id, kind, text }])
    setTimeout(() => setToasts(t => t.filter(x => x.id !== id)), kind === 'err' ? 6000 : 3500)
  }, [])

  const reloadDevices = useCallback(async () => { setDevices(await api<Device[]>('GET', '/api/devices')) }, [])

  useEffect(() => {
    const h = () => setUser(null)
    window.addEventListener('rh:unauthorized', h)
    return () => window.removeEventListener('rh:unauthorized', h)
  }, [])

  useEffect(() => {
    if (!user) return
    reloadDevices().catch(() => {})
    api<EventItem[]>('GET', '/api/events?limit=40').then(setEvents).catch(() => {})
    let es: EventSource | null = null
    let retry: number | undefined
    const connect = () => {
      es = new EventSource('/api/stream')
      es.addEventListener('broker', e => setBroker(JSON.parse((e as MessageEvent).data).connected))
      es.addEventListener('device', e => {
        const d = JSON.parse((e as MessageEvent).data)
        setDevices(list => d.deleted ? list.filter(x => x.id !== d.id)
          : list.some(x => x.id === d.id) ? list.map(x => x.id === d.id ? d : x) : [...list, d])
      })
      es.addEventListener('relay', e => {
        const r = JSON.parse((e as MessageEvent).data)
        if (r.state !== 'ON' && r.state !== 'OFF' && !/^\d+$/.test(r.state ?? '')) return
        setDevices(list => list.map(d => d.id !== r.deviceId ? d : {
          ...d, channels: d.channels.map(c => c.id === r.channelId ? { ...c, state: r.state, reportedAt: r.at } : c),
        }))
      })
      es.addEventListener('event', e => setEvents(ev => [JSON.parse((e as MessageEvent).data), ...ev].slice(0, 200)))
      es.addEventListener('wifiop', e => { const o = JSON.parse((e as MessageEvent).data); if (o) setWifiOps(w => ({ ...w, [o.operationId]: o })) })
      es.onerror = () => { setBroker(false); es?.close(); retry = window.setTimeout(() => { reloadDevices().catch(() => {}); connect() }, 3000) }
    }
    connect()
    return () => { es?.close(); clearTimeout(retry) }
  }, [user, reloadDevices])

  return (
    <Ctx.Provider value={{ user, setUser, devices, reloadDevices, broker, events, wifiOps, toasts, toast, theme, setTheme }}>
      {children}
    </Ctx.Provider>
  )
}
