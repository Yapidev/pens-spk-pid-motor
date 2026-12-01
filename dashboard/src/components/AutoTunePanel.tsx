"use client";

import React, { useId, useState } from "react";
import { Activity, Eye, EyeOff, Square } from "lucide-react";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { cn } from "@/lib/utils";
import type { AutoTuneCandidate, FopdtModel } from "@/types/telemetry";

interface AutoTunePanelProps {
  hydrated: boolean;
  connected: boolean;
  isIdentifying: boolean;
  identifyProgressPct: number;
  model: FopdtModel | null;
  candidates: AutoTuneCandidate[];
  showModelOverlay: boolean;
  onStartIdentify: (stepPwm: number) => void;
  onCancelIdentify: () => void;
  onToggleModelOverlay: () => void;
  onApplyCandidate: (candidate: AutoTuneCandidate, withFeedforward: boolean) => void;
}

export const AutoTunePanel = React.memo(function AutoTunePanel({
  hydrated,
  connected,
  isIdentifying,
  identifyProgressPct,
  model,
  candidates,
  showModelOverlay,
  onStartIdentify,
  onCancelIdentify,
  onToggleModelOverlay,
  onApplyCandidate,
}: AutoTunePanelProps) {
  const [stepPwmInput, setStepPwmInput] = useState("160");
  const pwmId = useId();
  const isDisabled = hydrated && !connected;

  const parsedPwm = Number.parseInt(stepPwmInput, 10);
  const validPwm = Number.isFinite(parsedPwm)
    ? Math.max(60, Math.min(240, parsedPwm))
    : 160;

  return (
    <div className="panel-isolated flex flex-col gap-3 p-4">
      {/* Top Row: Step PWM Controls + FOPDT Model Readout (or Idle Description) */}
      <div className="flex flex-col gap-3 lg:flex-row lg:items-center lg:justify-between lg:gap-4">
        <div className="flex flex-wrap items-center gap-2">
          <label
            htmlFor={pwmId}
            className="shrink-0 font-mono text-xs text-muted-foreground"
          >
            PWM
          </label>
          <Input
            id={pwmId}
            type="number"
            inputMode="numeric"
            min={60}
            max={240}
            step={10}
            disabled={isDisabled || isIdentifying}
            value={stepPwmInput}
            onChange={(e) => setStepPwmInput(e.target.value)}
            className="h-8 w-16 rounded-lg border-input bg-[var(--bg-canvas)] px-2 text-right font-mono text-xs tabular-nums shadow-none md:text-xs dark:bg-[var(--bg-canvas)]"
          />
          {isIdentifying ? (
            <Button
              type="button"
              variant="destructive"
              size="xs"
              onClick={onCancelIdentify}
              className="h-8 gap-1.5 rounded-lg px-3 text-xs font-semibold shadow-none"
            >
              <Square aria-hidden="true" className="size-3" />
              <span>Batal</span>
            </Button>
          ) : (
            <Button
              type="button"
              variant="default"
              size="xs"
              disabled={isDisabled}
              onClick={() => onStartIdentify(validPwm)}
              className="h-8 gap-1.5 rounded-lg px-3 text-xs font-semibold shadow-none"
            >
              <Activity aria-hidden="true" className="size-3.5" />
              <span>Identifikasi</span>
            </Button>
          )}
        </div>

        {isIdentifying ? (
          <div className="flex min-w-0 flex-1 flex-col gap-1.5 lg:max-w-md">
            <div className="flex items-center justify-between font-mono text-[0.6875rem] text-muted-foreground">
              <span>Menjalankan Uji Open-Loop Step...</span>
              <span className="tabular-nums">{identifyProgressPct}%</span>
            </div>
            <div className="h-1.5 w-full overflow-hidden rounded-full bg-[var(--bg-subtle)]">
              <div
                className="h-full w-full origin-left bg-[var(--accent-phoenix)] motion-safe:transition-transform motion-safe:duration-150"
                style={{
                  transform: `scaleX(${Math.max(0, Math.min(1, identifyProgressPct / 100))})`,
                }}
              />
            </div>
          </div>
        ) : model ? (
          <div className="flex min-w-0 flex-1 flex-wrap items-center justify-between gap-x-4 gap-y-2 border-border lg:border-l lg:pl-4">
            <div className="flex flex-wrap items-center gap-x-3 gap-y-1">
              <Badge
                variant="outline"
                className="rounded-md border-border bg-[var(--bg-canvas)] px-1.5 py-0.5 font-mono text-[0.625rem] text-[var(--ink-secondary)]"
              >
                FOPDT
              </Badge>
              <span className="font-mono text-xs text-foreground">
                G(s) = {model.gainK.toFixed(2)}·e^(-{model.thetaSec.toFixed(2)}s) / (
                {model.tauSec.toFixed(2)}s + 1)
              </span>
              <span className="hidden h-3.5 w-px bg-border xl:block" aria-hidden="true" />
              <div className="flex flex-wrap items-center gap-x-3 font-mono text-xs tabular-nums text-muted-foreground">
                <span>
                  K <strong className="text-foreground">{model.gainK.toFixed(2)}</strong>
                </span>
                <span>
                  τ <strong className="text-foreground">{model.tauSec.toFixed(2)}s</strong>
                </span>
                <span>
                  θ <strong className="text-foreground">{model.thetaSec.toFixed(2)}s</strong>
                </span>
                <span>
                  y∞ <strong className="text-foreground">{model.yInfRpm.toFixed(0)} RPM</strong>
                </span>
              </div>
            </div>

            <div className="flex items-center gap-2.5">
              <span className="font-mono text-xs text-muted-foreground">
                R²{" "}
                <strong
                  className={cn(
                    "tabular-nums",
                    model.rSquared >= 0.92
                      ? "text-[var(--accent-ok)]"
                      : "text-[var(--accent-warn)]"
                  )}
                >
                  {(model.rSquared * 100).toFixed(1)}%
                </strong>
              </span>
              <Button
                type="button"
                variant="outline"
                size="xs"
                onClick={onToggleModelOverlay}
                className="h-7 gap-1.5 rounded-lg border-input bg-[var(--bg-canvas)] px-2.5 text-xs text-[var(--ink-secondary)] shadow-none hover:text-foreground dark:bg-[var(--bg-canvas)]"
              >
                {showModelOverlay ? (
                  <Eye aria-hidden="true" className="size-3.5 text-[var(--accent-ok)]" />
                ) : (
                  <EyeOff aria-hidden="true" className="size-3.5" />
                )}
                <span>Kurva Model</span>
              </Button>
            </div>
          </div>
        ) : (
          <div className="flex flex-1 flex-col justify-center gap-0.5 border-border lg:border-l lg:pl-4">
            <div className="text-xs font-semibold text-foreground">
              Auto-Tuning Analitis (IMC, Cohen-Coon, Ziegler-Nichols)
            </div>
            <p className="text-xs leading-relaxed text-[var(--ink-secondary)]">
              Klik <strong className="font-semibold text-foreground">Identifikasi</strong> untuk
              menjalankan Open-Loop Step 3.4 detik, mengekstrak model FOPDT (K, τ, θ), dan
              menghitung gain PID beserta Feedforward Kff secara otomatis.
            </p>
          </div>
        )}
      </div>

      {/* Bottom Row: Full-Width 3 Analytical Tuning Cards (zero cramped wrapping or truncation) */}
      {candidates.length > 0 ? (
        <div className="grid grid-cols-1 gap-2.5 border-t border-border pt-3 sm:grid-cols-3">
          {candidates.map((c) => (
            <div
              key={c.id}
              className="flex flex-col justify-between gap-2.5 rounded-lg border border-border bg-[var(--bg-canvas)] p-3"
            >
              <div className="flex items-center justify-between gap-2">
                <span className="text-xs font-semibold text-foreground whitespace-nowrap">
                  {c.name}
                </span>
                <span className="rounded-md bg-[var(--bg-subtle)] px-2 py-0.5 text-[0.6875rem] font-medium text-[var(--ink-secondary)] whitespace-nowrap">
                  {c.tag}
                </span>
              </div>

              <div className="grid grid-cols-3 gap-2 rounded-md border border-border/60 bg-[var(--bg-surface)] px-2.5 py-1.5 font-mono text-xs tabular-nums">
                <div>
                  <span className="block text-[0.625rem] text-muted-foreground">Kp</span>
                  <span className="font-semibold text-foreground">{c.kp.toFixed(2)}</span>
                </div>
                <div>
                  <span className="block text-[0.625rem] text-muted-foreground">Ki</span>
                  <span className="font-semibold text-foreground">{c.ki.toFixed(2)}</span>
                </div>
                <div>
                  <span className="block text-[0.625rem] text-muted-foreground">Kd</span>
                  <span className="font-semibold text-foreground">{c.kd.toFixed(3)}</span>
                </div>
              </div>

              <div className="flex items-center gap-2">
                <Button
                  type="button"
                  variant="outline"
                  size="xs"
                  disabled={isDisabled || isIdentifying}
                  onClick={() => onApplyCandidate(c, false)}
                  className="h-7 flex-1 rounded-lg border-input bg-[var(--bg-surface)] px-2.5 text-xs font-medium shadow-none dark:bg-[var(--bg-surface)]"
                >
                  Pakai PID
                </Button>
                <Button
                  type="button"
                  variant="default"
                  size="xs"
                  disabled={isDisabled || isIdentifying}
                  onClick={() => onApplyCandidate(c, true)}
                  title={`Terapkan PID + Feedforward Kff=${c.recommendedKff.toFixed(2)}`}
                  className="h-7 flex-1 rounded-lg px-2.5 text-xs font-semibold shadow-none"
                >
                  + 2-DOF
                </Button>
              </div>
            </div>
          ))}
        </div>
      ) : null}
    </div>
  );
});
