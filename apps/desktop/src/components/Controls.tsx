import { useEffect, useRef, useState, type ReactNode } from "react";
import { ChevronDown, LoaderCircle, X, type LucideIcon } from "lucide-react";

export function ProgressNotice({ task }: { task: string }) {
  const [seconds, setSeconds] = useState(0);
  useEffect(() => {
    const start = performance.now();
    const timer = window.setInterval(() => setSeconds(Math.floor((performance.now() - start) / 1000)), 1000);
    return () => window.clearInterval(timer);
  }, []);
  if (!seconds) return null;
  return <div className="toast-banner progress-notice" role="status">
    <LoaderCircle size={16} className="spin" />{task}<span className="mono" aria-hidden="true">{seconds} s</span>
  </div>;
}

type ButtonProps = {
  label: string;
  icon: LucideIcon;
  onClick: () => void;
  active?: boolean;
  disabled?: boolean;
};

export function Tool({ label, icon: Icon, active, ...props }: ButtonProps) {
  return <button className="tool" aria-pressed={active} title={label} aria-label={label} {...props}>
    <Icon size={17} />
  </button>;
}

export function Menu({ label, trigger, children, align = "left", className = "", disabled, arrow = true }: {
  label: string; trigger: ReactNode; children: ReactNode; align?: "left" | "right";
  className?: string; disabled?: boolean; arrow?: boolean;
}) {
  const [open, setOpen] = useState(false);
  const ref = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!open) return;
    const closeOutside = (event: Event) => {
      if (!ref.current?.contains(event.target as Node)) setOpen(false);
    };
    const escape = (event: KeyboardEvent) => {
      if (event.key === "Escape") {
        setOpen(false);
        ref.current?.querySelector("button")?.focus();
      }
    };
    document.addEventListener("pointerdown", closeOutside);
    document.addEventListener("focusin", closeOutside);
    document.addEventListener("keydown", escape);
    return () => {
      document.removeEventListener("pointerdown", closeOutside);
      document.removeEventListener("focusin", closeOutside);
      document.removeEventListener("keydown", escape);
    };
  }, [open]);
  return <div ref={ref} className="menu-wrap">
    <button className={className} title={label} aria-label={label} aria-expanded={open}
      disabled={disabled} onClick={() => setOpen(!open)}>
      {trigger}{arrow && <ChevronDown size={14} />}
    </button>
    {open && <div className={"menu menu-" + align} onClick={e => {
      if ((e.target as Element).closest("button")) setOpen(false);
    }}>{children}</div>}
  </div>;
}

export function Modal({ title, onClose, children, className }: { title: string; className?: string; onClose: () => void; children: ReactNode }) {
  const ref = useRef<HTMLDialogElement>(null);
  useEffect(() => {
    const dialog = ref.current!;
    dialog.showModal();
    return () => dialog.close();
  }, []);
  return <dialog className={className} aria-label={title} ref={ref} onCancel={onClose} onClick={e => {
    if (e.target === e.currentTarget) onClose();
  }}>
    <section>
      <div className="modal-title">{title}<Tool icon={X} label="关闭" onClick={onClose} /></div>
      {children}
    </section>
  </dialog>;
}

export function PartIcon({ color = "#7689a2", size = 18 }: { color?: string; size?: number }) {
  return <svg width={size} height={size} viewBox="0 0 20 20" fill={color} aria-hidden="true">
    <path d="M10 1 18 5.5V14.5L10 19 2 14.5V5.5Z" />
    <path d="M2 5.5 10 10 18 5.5 10 1Z" fill="white" opacity=".35" />
    <path d="M10 10 18 5.5V14.5L10 19Z" fill="#0a1f43" opacity=".23" />
    <path d="M2 5.5 10 10 18 5.5M10 10V19" stroke="white" strokeWidth=".9" opacity=".85" />
  </svg>;
}
