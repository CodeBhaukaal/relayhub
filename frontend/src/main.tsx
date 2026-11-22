import { StrictMode } from 'react'
import { createRoot } from 'react-dom/client'
import { BrowserRouter } from 'react-router-dom'
import './index.css'
import { StoreProvider } from './store'
import App from './App'

// Installable app (PWA): service worker + remember the browser's install prompt
if ('serviceWorker' in navigator && location.protocol === 'https:') {
  window.addEventListener('load', () => navigator.serviceWorker.register('/sw.js').catch(() => {}))
}
window.addEventListener('beforeinstallprompt', e => { e.preventDefault(); (window as any).__rhInstall = e; window.dispatchEvent(new Event('rh:installable')) })

createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <BrowserRouter>
      <StoreProvider>
        <App />
      </StoreProvider>
    </BrowserRouter>
  </StrictMode>,
)
