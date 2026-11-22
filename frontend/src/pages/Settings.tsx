import { useEffect, useState } from 'react'
import { RefreshCw, ShieldAlert, ShieldCheck, Smartphone, Download, CheckCircle2 } from 'lucide-react'
import { api } from '../api'
import { useStore } from '../store'
import { PageHeader, Pill } from '../components/ui'

export default function SettingsPage() {
  const { toast, setUser } = useStore()
  const [sys, setSys] = useState<any>(null)
  const [pw, setPw] = useState({ current: '', next: '', confirm: '' })
  const load = () => api('GET', '/api/system').then(setSys).catch(e => toast('err', e.message))
  useEffect(() => { load() }, []) // eslint-disable-line

  const change = async (e: React.FormEvent) => {
    e.preventDefault()
    if (pw.next !== pw.confirm) return toast('err', 'Passwords do not match')
    try { await api('POST', '/api/auth/password', { Current: pw.current, Next: pw.next }); toast('ok', 'Password changed — sign in again'); setUser(null) }
    catch (x: any) { toast('err', x.message) }
  }

  return (
    <>
      <PageHeader title="Settings" sub="Account and broker connection. Secrets are kept server-side and never sent to the browser." />
      <div className="grid gap-6 lg:grid-cols-2">
        <section className="card p-5">
          <div className="mb-4 flex items-center justify-between"><h2 className="font-semibold">EMQX connection</h2><button className="btn-ghost h-8 px-3 text-xs" onClick={load}><RefreshCw size={14} />Test</button></div>
          {sys && <dl className="space-y-3 text-sm">
            {[
              ['Broker', <span className="font-mono text-xs">{sys.broker}</span>],
              ['Backend MQTT session', sys.mqttConnected ? <Pill tone="ok">connected</Pill> : <Pill tone="err">disconnected</Pill>],
              ['Backend MQTT user', <span className="font-mono text-xs">{sys.mqttUser}</span>],
              ['Management API', sys.emqxApi.reachable ? <Pill tone="ok">reachable</Pill> : <Pill tone="err">{sys.emqxApi.error}</Pill>],
              ['TLS CA pinned', sys.tlsCAPinned ? <Pill tone="ok">yes</Pill> : <Pill tone="warn">no</Pill>],
              ['TLS hostname verified', sys.tlsHostnameVerified ? <Pill tone="ok">yes</Pill> : <Pill tone="warn">no – demo certificate</Pill>],
            ].map(([k, v], i) => <div key={i} className="flex items-center justify-between gap-4"><dt className="muted">{k}</dt><dd>{v}</dd></div>)}
          </dl>}
          {sys && !sys.tlsHostnameVerified && (
            <p className="mt-4 flex gap-2 rounded-xl bg-amber-500/10 p-3 text-xs text-amber-700 dark:text-amber-400"><ShieldAlert size={16} className="shrink-0" />
              EMQX is serving its bundled demo certificate (CN=Server). Install a real certificate for the broker hostname (e.g. Let's Encrypt) and set MQTT_TLS_INSECURE_SKIP_HOSTNAME=false — see docs/SECURITY.md.</p>
          )}
          {sys?.tlsHostnameVerified && <p className="mt-4 flex gap-2 text-xs text-emerald-600"><ShieldCheck size={16} />TLS fully verified.</p>}
        </section>
        <InstallCard />
        <section className="card p-5">
          <h2 className="mb-4 font-semibold">Change password</h2>
          <form onSubmit={change} className="space-y-3">
            <div><label className="label">Current password</label><input className="input" type="password" autoComplete="current-password" required value={pw.current} onChange={e => setPw({ ...pw, current: e.target.value })} /></div>
            <div><label className="label">New password (min 10)</label><input className="input" type="password" autoComplete="new-password" minLength={10} required value={pw.next} onChange={e => setPw({ ...pw, next: e.target.value })} /></div>
            <div><label className="label">Confirm</label><input className="input" type="password" autoComplete="new-password" required value={pw.confirm} onChange={e => setPw({ ...pw, confirm: e.target.value })} /></div>
            <button className="btn-primary">Update password</button>
          </form>
        </section>
      </div>
    </>
  )
}

/** Install RelayHub as an app: Chrome/Edge native prompt, iPhone instructions, or "already installed". */
function InstallCard() {
  const [prompt, setPrompt] = useState<any>((window as any).__rhInstall || null)
  const standalone = window.matchMedia('(display-mode: standalone)').matches || (navigator as any).standalone === true
  const ios = /iphone|ipad|ipod/i.test(navigator.userAgent)
  const inApp = /RelayHubApp/.test(navigator.userAgent)
  useEffect(() => {
    const h = () => setPrompt((window as any).__rhInstall)
    window.addEventListener('rh:installable', h)
    return () => window.removeEventListener('rh:installable', h)
  }, [])
  const install = async () => {
    if (!prompt) return
    prompt.prompt()
    await prompt.userChoice.catch(() => {})
    ;(window as any).__rhInstall = null
    setPrompt(null)
  }
  return (
    <section className="card p-5 lg:col-span-2">
      <h2 className="mb-2 flex items-center gap-2 font-semibold"><Smartphone size={18} />Mobile app</h2>
      {standalone || inApp ? (
        <p className="flex items-center gap-2 text-sm text-emerald-600"><CheckCircle2 size={16} />RelayHub is running as an installed app.</p>
      ) : (
        <div className="space-y-3 text-sm">
          <p className="muted">Install RelayHub on your phone or PC – it opens full-screen from the home screen like a normal app.</p>
          {prompt && <button className="btn-primary" onClick={install}><Download size={16} />Install app</button>}
          {!prompt && !ios && <p><b>Android (Chrome):</b> menu <b>⋮</b> → <b>Install app</b> / <b>Add to Home screen</b>. <span className="muted">Needs the site on https.</span></p>}
          {ios && <p><b>iPhone / iPad (Safari):</b> tap <b>Share</b> → <b>Add to Home Screen</b>.</p>}
          <p className="muted text-xs">Prefer an APK file? Open <b>RelayHub Flasher → Mobile App</b> on a PC: it builds an Android app for this website and shows a QR code to install it.</p>
        </div>
      )}
    </section>
  )
}
