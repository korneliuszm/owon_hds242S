// From Fyfar's OpenOSC Panel v0.31.0 (05c0214), src/ui.tsx Btn and src/io/core.ts download: MIT, see flasher/LICENSE.
// Changed for the flasher: no clsx, no popover target.
import type { ReactNode } from 'react';

export function Btn({ children, onClick, tone = 'neutral', active, className, title, disabled }: {
  children: ReactNode; onClick?: () => void; tone?: 'neutral' | 'accent' | 'success' | 'danger' | 'amber';
  active?: boolean; className?: string; title?: string; disabled?: boolean;
}) {
  const tones = {
    neutral: active ? 'border-accent/60 bg-accent/15 text-fg' : 'border-border bg-surface text-fg hover:border-muted',
    accent: 'border-accent bg-accent text-on-accent hover:brightness-110',
    success: active ? 'border-success bg-success text-on-fill' : 'border-success/40 bg-success/10 text-success hover:bg-success/20',
    danger: active ? 'border-danger bg-danger text-on-danger' : 'border-danger/40 bg-danger/10 text-danger hover:bg-danger/20',
    amber: active ? 'border-amber bg-amber text-on-fill' : 'border-amber/40 bg-amber/10 text-amber hover:bg-amber/20',
  };
  const base = 'inline-flex items-center justify-center gap-1.5 rounded-md border px-3 py-1.5 text-xs font-semibold transition-colors disabled:opacity-40';
  return (
    <button title={title} disabled={disabled} onClick={onClick} className={[base, tones[tone], className].filter(Boolean).join(' ')}>
      {children}
    </button>
  );
}

export function download(name: string, blob: Blob) {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 5000);
}
