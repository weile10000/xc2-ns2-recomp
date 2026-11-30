import { invoke } from '@tauri-apps/api/core';
import {
  createIcons,
  Play, Settings, FolderOpen, Info, CircleCheck, CircleX, TriangleAlert, CircleAlert, FileText,
  Save, Undo2, Folder, Monitor, Volume2, Mouse, Gamepad2, LoaderCircle, FolderSearch, Wrench,
  ShieldCheck, Keyboard, HardDrive, FileArchive, Terminal, ListChecks, Hammer, Circle, Sparkles, Gauge,
  Download, RefreshCw, RotateCw, CircleArrowUp, Languages, Package,
  Plus, ChevronUp, ChevronDown, ChevronRight, GripVertical,
  Trash2, ShieldOff, Upload, ScrollText, X,
} from 'lucide';

const ICONS = {
  Play, Settings, FolderOpen, Info, CircleCheck, CircleX, TriangleAlert, CircleAlert, FileText,
  Save, Undo2, Folder, Monitor, Volume2, Mouse, Gamepad2, LoaderCircle, FolderSearch, Wrench,
  ShieldCheck, Keyboard, HardDrive, FileArchive, Terminal, ListChecks, Hammer, Circle, Sparkles, Gauge,
  Download, RefreshCw, RotateCw, CircleArrowUp, Languages, Package,
  Plus, ChevronUp, ChevronDown, ChevronRight, GripVertical,
  Trash2, ShieldOff, Upload, ScrollText, X,
};

/** Calls a Rust command. */
export const api = (cmd, args) => invoke(cmd, args);

/**
 * Native names for the language codes a voice subtitle pack may use. The pack file is `<code>.json`
 * and the code is free-form, so this only covers the ones worth a readable label - anything else is
 * shown as the raw stem, which is also what the game itself would ask for.
 */
export const VOICE_LANG_NAMES = {
  fr: 'Français', de: 'Deutsch', it: 'Italiano', es: 'Español', ko: '한국어', ar: 'العربية',
  ru: 'Русский', pt: 'Português', 'pt-br': 'Português (BR)', pl: 'Polski', nl: 'Nederlands',
  tr: 'Türkçe', uk: 'Українська', vi: 'Tiếng Việt', th: 'ไทย', id: 'Bahasa Indonesia',
};

export function esc(s) {
  return String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
}

/** Markup for a Lucide icon; call refreshIcons() after inserting it. */
export const icon = (name, cls = '') => `<i data-lucide="${name}" class="${cls}"></i>`;

export function refreshIcons() {
  createIcons({ icons: ICONS });
}

export function toast(message, kind = '') {
  const host = document.getElementById('toast');
  const el = document.createElement('div');
  el.className = `toast ${kind}`;
  el.textContent = message;
  host.appendChild(el);
  setTimeout(() => el.remove(), kind === 'error' ? 7000 : 3500);
}

export const errText = (e) => (typeof e === 'string' ? e : e?.message ?? String(e));
