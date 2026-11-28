import { useState } from 'react'
import { Power } from 'lucide-react'
import { api, type User } from '../api'
import { useStore } from '../store'

export default function Login() {
  const { setUser } = useStore()
  const [u, setU] = useState('')
  const [p, setP] = useState('')
  const [err, setErr] = useState('')
  const [busy, setBusy] = useState(false)
  const [remember, setRemember] = useState(() => { try { return localStorage.getItem('rh-remember') !== '0' } catch { return true } })
  const submit = async (e: React.FormEvent) => {
    e.preventDefault(); setBusy(true); setErr('')
    try { try { localStorage.setItem('rh-remember', remember ? '1' : '0') } catch {}
      setUser(await api<User>('POST', '/api/auth/login', { Username: u, Password: p, Remember: remember })) }
    catch (x: any) { setErr(x.message) } finally { setBusy(false) }
  }
  return (
    <div className="grid min-h-full place-items-center p-4">
      <form onSubmit={submit} className="card w-full max-w-sm p-7">
        <div className="mb-6 flex items-center gap-3">
          <div className="grid size-10 place-items-center rounded-xl bg-emerald-500 text-emerald-950"><Power size={20} strokeWidth={2.75} /></div>
          <div><h1 className="font-semibold">RelayHub</h1><p className="muted text-xs">Sign in to control your devices</p></div>
        </div>
        <label className="label" htmlFor="u">Username</label>
        <input id="u" className="input mb-4" autoComplete="username" value={u} onChange={e => setU(e.target.value)} required autoFocus />
        <label className="label" htmlFor="p">Password</label>
        <input id="p" type="password" className="input" autoComplete="current-password" value={p} onChange={e => setP(e.target.value)} required />
        <label className="mt-4 flex cursor-pointer select-none items-center gap-2.5 text-sm">
          <input type="checkbox" className="size-4 accent-emerald-500" checked={remember} onChange={e => setRemember(e.target.checked)} />
          Remember me <span className="muted text-xs">(stay signed in for 30 days)</span>
        </label>
        {err && <p className="mt-3 text-sm text-rose-500" role="alert">{err}</p>}
        <button className="btn-primary mt-6 w-full" disabled={busy}>{busy ? 'Signing in…' : 'Sign in'}</button>
      </form>
    </div>
  )
}
