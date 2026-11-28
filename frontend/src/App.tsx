import { useEffect, useState } from 'react'
import { NavLink, Navigate, Route, Routes, useLocation } from 'react-router-dom'
import { LayoutGrid, Gauge, Cpu, ScrollText, Settings, LogOut, Moon, Sun, Menu, Power, X } from 'lucide-react'
import { api, type User } from './api'
import { useStore } from './store'
import { Toasts } from './components/ui'
import Login from './pages/Login'
import Overview from './pages/Overview'
import Dashboard from './pages/Dashboard'
import Devices from './pages/Devices'
import DeviceDetail from './pages/DeviceDetail'
import Activity from './pages/Activity'
import SettingsPage from './pages/Settings'

const NAV = [
  { to: '/', label: 'Dashboard', icon: LayoutGrid, end: true },
  { to: '/overview', label: 'Overview', icon: Gauge },
  { to: '/devices', label: 'Devices', icon: Cpu },
  { to: '/activity', label: 'Activity', icon: ScrollText },
  { to: '/settings', label: 'Settings', icon: Settings },
]

export default function App() {
  const { user, setUser, broker, devices, theme, setTheme } = useStore()
  const [checking, setChecking] = useState(true)
  const [nav, setNav] = useState(false)
  const loc = useLocation()
  useEffect(() => {
    // Only a real 401 means "signed out". Network errors (app cold start, server
    // restarting, phone offline) are retried instead of dropping to the login page.
    let stop = false, t: number | undefined
    const check = (attempt: number) => api<User>('GET', '/api/auth/me')
      .then(u => { if (!stop) { setUser(u); setChecking(false) } })
      .catch((e: any) => {
        if (stop) return
        if (e?.status === 401 || e?.status === 403 || attempt >= 5) setChecking(false)
        else t = window.setTimeout(() => check(attempt + 1), 1000 * (attempt + 1))
      })
    check(0)
    return () => { stop = true; clearTimeout(t) }
  }, [setUser])
  useEffect(() => setNav(false), [loc.pathname])

  if (checking) return <div className="grid h-full place-items-center"><div className="size-8 animate-spin rounded-full border-2 border-emerald-500 border-t-transparent" /></div>
  if (!user) return <><Login /><Toasts /></>

  const online = devices.filter(d => d.online).length
  const logout = async () => { await api('POST', '/api/auth/logout').catch(() => {}); setUser(null) }

  const sidebar = (
    <nav className="flex h-full flex-col gap-1 p-3" aria-label="Main">
      <div className="mb-5 flex items-center gap-2.5 px-3 pt-2">
        <div className="grid size-8 place-items-center rounded-xl bg-emerald-500 text-emerald-950"><Power size={17} strokeWidth={2.75} /></div>
        <span className="text-[15px] font-semibold tracking-tight">RelayHub</span>
      </div>
      {NAV.map(({ to, label, icon: I, end }) => (
        <NavLink key={to} to={to} end={end}
          className={({ isActive }) => `flex items-center gap-3 rounded-xl px-3 h-10 text-sm font-medium transition ${isActive
            ? 'bg-zinc-900 text-white dark:bg-white/[0.08]' : 'text-zinc-600 hover:bg-zinc-100 dark:text-zinc-400 dark:hover:bg-white/[0.04] dark:hover:text-zinc-100'}`}>
          <I size={18} />{label}
        </NavLink>
      ))}
      <div className="mt-auto space-y-1">
        <button className="flex w-full items-center gap-3 rounded-xl px-3 h-10 text-sm text-zinc-600 hover:bg-zinc-100 dark:text-zinc-400 dark:hover:bg-white/[0.04]"
          onClick={() => setTheme(theme === 'dark' ? 'light' : 'dark')}>
          {theme === 'dark' ? <Sun size={18} /> : <Moon size={18} />}{theme === 'dark' ? 'Light theme' : 'Dark theme'}
        </button>
        <button className="flex w-full items-center gap-3 rounded-xl px-3 h-10 text-sm text-zinc-600 hover:bg-zinc-100 dark:text-zinc-400 dark:hover:bg-white/[0.04]" onClick={logout}>
          <LogOut size={18} />Sign out ({user.username})
        </button>
      </div>
    </nav>
  )

  return (
    <div className="flex h-full">
      <aside className="hidden w-60 shrink-0 border-r border-zinc-200 bg-white lg:block dark:border-white/[0.06] dark:bg-[#12141a]">{sidebar}</aside>
      {nav && (
        <div className="fixed inset-0 z-40 lg:hidden" onClick={() => setNav(false)}>
          <div className="absolute inset-0 bg-black/50" />
          <aside className="absolute inset-y-0 left-0 w-64 bg-white dark:bg-[#12141a]" onClick={e => e.stopPropagation()}>
            <button className="absolute right-3 top-4 p-2" onClick={() => setNav(false)} aria-label="Close menu"><X size={18} /></button>
            {sidebar}
          </aside>
        </div>
      )}
      <div className="flex min-w-0 flex-1 flex-col">
        <header className="sticky top-0 z-30 flex h-14 items-center gap-3 border-b border-zinc-200 bg-white/80 px-4 backdrop-blur dark:border-white/[0.06] dark:bg-[#0f1115]/80 lg:px-8">
          <button className="-ml-1 rounded-lg p-2 lg:hidden" onClick={() => setNav(true)} aria-label="Open menu"><Menu size={20} /></button>
          <div className="ml-auto flex items-center gap-4 text-xs">
            <span className="flex items-center gap-2" title="Backend connection to EMQX">
              <span className={`size-2 rounded-full ${broker ? 'bg-emerald-500' : 'bg-rose-500'}`} />
              <span className="muted hidden sm:inline">Broker</span> {broker ? 'connected' : 'disconnected'}
            </span>
            <span className="muted">{online}/{devices.length} devices online</span>
          </div>
        </header>
        <main className="mx-auto w-full max-w-7xl flex-1 px-4 py-6 lg:px-8 lg:py-8">
          <Routes>
            <Route path="/" element={<Dashboard />} />
            <Route path="/overview" element={<Overview />} />
            <Route path="/devices" element={<Devices />} />
            <Route path="/devices/:id" element={<DeviceDetail />} />
            <Route path="/activity" element={<Activity />} />
            <Route path="/settings" element={<SettingsPage />} />
            <Route path="*" element={<Navigate to="/" replace />} />
          </Routes>
        </main>
      </div>
      <Toasts />
    </div>
  )
}
