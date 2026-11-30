"use client";

import React, { useCallback, useEffect, useLayoutEffect, useRef, useState } from "react";
import { ArrowLeft, ArrowRight, Check, X } from "lucide-react";
import { Button } from "@/components/ui/button";
import { cn } from "@/lib/utils";
import type { WorkspaceView } from "@/components/TopBar";

export interface TourStep {
  id: string;
  target: string;
  title: string;
  description: string;
  preferredSide?: "top" | "bottom" | "left" | "right";
  ensureView?: WorkspaceView;
}

export const ONBOARDING_STEPS: TourStep[] = [
  {
    id: "source",
    target: "source-selector",
    title: "Pilih Sumber Koneksi",
    description:
      "Gunakan Simulator 24V untuk uji coba langsung di browser, atau pilih USB Serial / WS Bridge untuk terhubung ke hardware Arduino DUE (115200 baud).",
    preferredSide: "bottom",
    ensureView: "dashboard",
  },
  {
    id: "drive",
    target: "drive-control",
    title: "Kendali Power & Setpoint",
    description:
      "Tekan tombol Power untuk menyalakan/mematikan motor, pilih Closed-Loop atau Open-Loop, atur Setpoint (-750 hingga +750 RPM) termasuk balik arah CW/CCW, lalu klik Step Test.",
    preferredSide: "left",
    ensureView: "dashboard",
  },
  {
    id: "oscilloscope",
    target: "oscilloscope",
    title: "Osiloskop Real-Time 60 FPS",
    description:
      "Pantau kurva Actual RPM vs Setpoint secara langsung. Arahkan kursor untuk pembacaan floating tooltip, ganti sub-grafik (PWM / Err / Arus), aktifkan Freeze, Pin kurva, atau unduh PNG.",
    preferredSide: "bottom",
    ensureView: "dashboard",
  },
  {
    id: "pid",
    target: "pid-tuning",
    title: "Gauge Output & Parameter PID",
    description:
      "Lihat kecepatan RPM, arah putaran, daya, dan sinyal PWM pada gauge 180°. Geser slider Kp, Ki, Kd secara Live, pakai preset P/PI/PID/Fast, atau atur PPR & Ramp di Kalibrasi.",
    preferredSide: "left",
    ensureView: "dashboard",
  },
  {
    id: "bento",
    target: "bento-details",
    title: "Metrik Step, 2-DOF & LCD 16×2",
    description:
      "Evaluasi Rise Time, Overshoot, Settling ±2%, dan IAE. Aktifkan Feedforward 2-DOF atau Voltage Comp, uji Beban / Drop -3V / Stall, serta pantau mirror LCD 16×2.",
    preferredSide: "top",
    ensureView: "dashboard",
  },
  {
    id: "nav",
    target: "top-nav",
    title: "Auto-Tune, Bandingkan & Serial",
    description:
      "Buka Auto-Tune untuk identifikasi model FOPDT & tuning analitis otomatis, Bandingkan untuk menumpuk kurva A/B, atau Serial untuk mengirim perintah mentah ke firmware.",
    preferredSide: "bottom",
    ensureView: "dashboard",
  },
  {
    id: "logger-estop",
    target: "logger-estop",
    title: "Rekam CSV, Tema & E-STOP",
    description:
      "Rekam telemetri (REC) lalu ekspor ke file .csv untuk laporan praktikum, ganti tema gelap/terang, atau tekan E-STOP (pintasan keyboard ESC) untuk menghentikan motor seketika.",
    preferredSide: "bottom",
    ensureView: "dashboard",
  },
];

interface OnboardingTourProps {
  open: boolean;
  onClose: () => void;
  onEnsureView?: (view: WorkspaceView) => void;
}

interface RectBox {
  top: number;
  left: number;
  width: number;
  height: number;
}

const SPOTLIGHT_PAD = 6;
const POPOVER_GAP = 14;
const VIEWPORT_MARGIN = 12;

export const OnboardingTour = React.memo(function OnboardingTour({
  open,
  onClose,
  onEnsureView,
}: OnboardingTourProps) {
  const [stepIdx, setStepIdx] = useState(0);
  const [targetRect, setTargetRect] = useState<RectBox | null>(null);
  const [viewport, setViewport] = useState({ width: 1440, height: 900 });
  const cardRef = useRef<HTMLDivElement | null>(null);
  const [cardSize, setCardSize] = useState({ width: 344, height: 196 });

  const step = ONBOARDING_STEPS[stepIdx] ?? ONBOARDING_STEPS[0];
  const isFirst = stepIdx === 0;
  const isLast = stepIdx === ONBOARDING_STEPS.length - 1;

  // Reset to step 0 each time tour opens
  useEffect(() => {
    if (open) {
      setStepIdx(0);
    }
  }, [open]);

  // Ensure the correct workspace view is active for the current step
  useEffect(() => {
    if (!open || !step.ensureView || !onEnsureView) return;
    onEnsureView(step.ensureView);
  }, [open, step.ensureView, onEnsureView]);

  const measureTarget = useCallback(() => {
    if (typeof window === "undefined") return;
    setViewport({ width: window.innerWidth, height: window.innerHeight });

    const el = document.querySelector<HTMLElement>(`[data-tour="${step.target}"]`);
    if (!el) {
      setTargetRect(null);
      return;
    }

    const r = el.getBoundingClientRect();
    setTargetRect({
      top: Math.max(4, r.top - SPOTLIGHT_PAD),
      left: Math.max(4, r.left - SPOTLIGHT_PAD),
      width: Math.min(window.innerWidth - 8, r.width + SPOTLIGHT_PAD * 2),
      height: Math.min(window.innerHeight - 8, r.height + SPOTLIGHT_PAD * 2),
    });
  }, [step.target]);

  // Scroll target into view on narrow viewports & track geometry on resize/scroll
  useEffect(() => {
    if (!open) return;

    const el = document.querySelector<HTMLElement>(`[data-tour="${step.target}"]`);
    if (el) {
      const r = el.getBoundingClientRect();
      const outOfView = r.top < 16 || r.bottom > window.innerHeight - 16;
      if (outOfView) {
        el.scrollIntoView({ behavior: "smooth", block: "center" });
      }
    }

    const rafId = requestAnimationFrame(measureTarget);
    const settleTimer = setTimeout(measureTarget, 260);

    const onViewportChange = () => measureTarget();
    window.addEventListener("resize", onViewportChange, { passive: true });
    window.addEventListener("scroll", onViewportChange, { passive: true });

    let ro: ResizeObserver | null = null;
    if (el && typeof ResizeObserver !== "undefined") {
      ro = new ResizeObserver(measureTarget);
      ro.observe(el);
    }

    return () => {
      cancelAnimationFrame(rafId);
      clearTimeout(settleTimer);
      window.removeEventListener("resize", onViewportChange);
      window.removeEventListener("scroll", onViewportChange);
      ro?.disconnect();
    };
  }, [open, step.target, measureTarget]);

  // Measure actual popover height/width for collision-free placement
  useLayoutEffect(() => {
    if (!open || !cardRef.current) return;
    const r = cardRef.current.getBoundingClientRect();
    if (r.width > 0 && r.height > 0) {
      setCardSize({ width: r.width, height: r.height });
    }
  }, [open, stepIdx]);

  const handleNext = useCallback(() => {
    if (isLast) {
      onClose();
    } else {
      setStepIdx((i) => Math.min(ONBOARDING_STEPS.length - 1, i + 1));
    }
  }, [isLast, onClose]);

  const handlePrev = useCallback(() => {
    setStepIdx((i) => Math.max(0, i - 1));
  }, []);

  // Keyboard navigation (capture Escape cleanly before global E-STOP listener)
  useEffect(() => {
    if (!open) return;
    const onKeyDown = (e: KeyboardEvent) => {
      if (e.key === "Escape") {
        e.preventDefault();
        e.stopPropagation();
        onClose();
      } else if (e.key === "ArrowRight" || e.key === "Enter") {
        e.preventDefault();
        handleNext();
      } else if (e.key === "ArrowLeft") {
        e.preventDefault();
        handlePrev();
      }
    };
    window.addEventListener("keydown", onKeyDown, true);
    return () => window.removeEventListener("keydown", onKeyDown, true);
  }, [open, onClose, handleNext, handlePrev]);

  if (!open) return null;

  // Smart collision-free popover positioning
  const cw = Math.min(cardSize.width, viewport.width - VIEWPORT_MARGIN * 2);
  const ch = cardSize.height;

  let popLeft = Math.round((viewport.width - cw) / 2);
  let popTop = Math.round((viewport.height - ch) / 2);

  if (targetRect) {
    const spaceTop = targetRect.top - VIEWPORT_MARGIN;
    const spaceBottom = viewport.height - (targetRect.top + targetRect.height) - VIEWPORT_MARGIN;
    const spaceLeft = targetRect.left - VIEWPORT_MARGIN;
    const spaceRight = viewport.width - (targetRect.left + targetRect.width) - VIEWPORT_MARGIN;

    const fitsSide = (side: "top" | "bottom" | "left" | "right"): boolean => {
      if (side === "bottom") return spaceBottom >= ch + POPOVER_GAP;
      if (side === "top") return spaceTop >= ch + POPOVER_GAP;
      if (side === "left") return spaceLeft >= cw + POPOVER_GAP;
      return spaceRight >= cw + POPOVER_GAP;
    };

    const preferred = step.preferredSide ?? "bottom";
    const order: Array<"top" | "bottom" | "left" | "right"> = [
      preferred,
      "bottom",
      "top",
      "left",
      "right",
    ];
    const chosen = order.find(fitsSide) ?? preferred;

    if (chosen === "bottom") {
      popTop = targetRect.top + targetRect.height + POPOVER_GAP;
      popLeft = targetRect.left + (targetRect.width - cw) / 2;
    } else if (chosen === "top") {
      popTop = targetRect.top - ch - POPOVER_GAP;
      popLeft = targetRect.left + (targetRect.width - cw) / 2;
    } else if (chosen === "left") {
      popLeft = targetRect.left - cw - POPOVER_GAP;
      popTop = targetRect.top + (targetRect.height - ch) / 2;
    } else {
      popLeft = targetRect.left + targetRect.width + POPOVER_GAP;
      popTop = targetRect.top + (targetRect.height - ch) / 2;
    }

    // Clamp inside viewport so it never clips off-screen on desktop or mobile
    popLeft = Math.max(
      VIEWPORT_MARGIN,
      Math.min(viewport.width - cw - VIEWPORT_MARGIN, Math.round(popLeft))
    );
    popTop = Math.max(
      VIEWPORT_MARGIN,
      Math.min(viewport.height - ch - VIEWPORT_MARGIN, Math.round(popTop))
    );
  }

  const progressRatio = (stepIdx + 1) / ONBOARDING_STEPS.length;

  return (
    <div
      role="dialog"
      aria-modal="true"
      aria-labelledby="onboarding-tour-title"
      aria-describedby="onboarding-tour-desc"
      className="fixed inset-0 z-50"
    >
      {/* Full-viewport SVG Spotlight Mask Backdrop */}
      <svg
        aria-hidden="true"
        onClick={onClose}
        className="fixed inset-0 size-full cursor-pointer"
      >
        <defs>
          <mask id="spk-spotlight-mask">
            <rect x="0" y="0" width="100%" height="100%" fill="white" />
            {targetRect ? (
              <rect
                x={targetRect.left}
                y={targetRect.top}
                width={targetRect.width}
                height={targetRect.height}
                rx="12"
                ry="12"
                fill="black"
              />
            ) : null}
          </mask>
        </defs>
        <rect
          x="0"
          y="0"
          width="100%"
          height="100%"
          fill="rgba(6, 8, 12, 0.72)"
          mask="url(#spk-spotlight-mask)"
        />
      </svg>

      {/* Crisp Highlight Frame around Active Target */}
      {targetRect ? (
        <div
          aria-hidden="true"
          style={{
            transform: `translate3d(${targetRect.left}px, ${targetRect.top}px, 0)`,
            width: targetRect.width,
            height: targetRect.height,
          }}
          className="pointer-events-none fixed left-0 top-0 rounded-xl border-2 border-[var(--accent-phoenix)] will-change-transform"
        />
      ) : null}

      {/* Matte Obsidian Popover Card */}
      <div
        ref={cardRef}
        key={step.id}
        style={{
          transform: `translate3d(${popLeft}px, ${popTop}px, 0)`,
          width: cw,
        }}
        className={cn(
          "tour-card-in phoenix-card fixed left-0 top-0 z-10 max-w-[calc(100vw-24px)] rounded-xl border border-[var(--border-control)] bg-[var(--bg-surface)] p-4 shadow-2xl will-change-transform"
        )}
      >
        {/* Top bar: Step counter + Close */}
        <div className="mb-2 flex items-center justify-between gap-2">
          <span className="font-mono text-[0.6875rem] font-semibold tracking-wider text-[var(--accent-sp)] tabular-nums">
            PANDUAN {stepIdx + 1} / {ONBOARDING_STEPS.length}
          </span>
          <Button
            type="button"
            variant="ghost"
            size="icon-xs"
            aria-label="Tutup panduan"
            onClick={onClose}
            className="size-6 rounded-md text-muted-foreground hover:text-foreground"
          >
            <X aria-hidden="true" className="size-3.5" />
          </Button>
        </div>

        <h3
          id="onboarding-tour-title"
          className="text-sm font-semibold tracking-tight text-foreground"
        >
          {step.title}
        </h3>
        <p
          id="onboarding-tour-desc"
          className="mt-1.5 text-xs leading-relaxed text-[var(--ink-secondary)]"
        >
          {step.description}
        </p>

        {/* Clean GPU-composited Progress Bar (no dots) */}
        <div className="mt-3.5 h-1 w-full overflow-hidden rounded-full bg-[var(--bg-subtle)]">
          <div
            style={{ transform: `scaleX(${progressRatio})` }}
            className="h-full w-full origin-left bg-[var(--accent-phoenix)] motion-safe:transition-transform motion-safe:duration-200"
          />
        </div>

        {/* Footer Controls */}
        <div className="mt-3 flex items-center justify-between gap-2">
          <Button
            type="button"
            variant="ghost"
            size="xs"
            onClick={onClose}
            className="h-7 rounded-lg px-2 text-xs text-muted-foreground hover:text-foreground"
          >
            Lewati
          </Button>

          <div className="flex items-center gap-1.5">
            {!isFirst ? (
              <Button
                type="button"
                variant="outline"
                size="xs"
                onClick={handlePrev}
                className="h-7 gap-1 rounded-lg border-input bg-[var(--bg-canvas)] px-2.5 text-xs font-medium text-foreground shadow-none hover:border-[var(--border-strong)] dark:bg-[var(--bg-canvas)]"
              >
                <ArrowLeft aria-hidden="true" className="size-3" />
                <span>Kembali</span>
              </Button>
            ) : null}

            <Button
              type="button"
              variant="default"
              size="xs"
              onClick={handleNext}
              className="h-7 gap-1 rounded-lg px-3 text-xs font-semibold shadow-none"
            >
              <span>{isLast ? "Mulai Gunakan" : "Lanjut"}</span>
              {isLast ? (
                <Check aria-hidden="true" className="size-3" />
              ) : (
                <ArrowRight aria-hidden="true" className="size-3" />
              )}
            </Button>
          </div>
        </div>
      </div>
    </div>
  );
});
