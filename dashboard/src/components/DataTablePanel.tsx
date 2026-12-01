"use client";

import React, { useEffect, useState } from "react";
import type { LinkStats, TelemetrySample } from "@/types/telemetry";

interface DataTablePanelProps {
  samplesRef: React.RefObject<TelemetrySample[]>;
  telemetryVersionRef: React.RefObject<number>;
  linkStatsRef: React.RefObject<LinkStats>;
  estimatorSel: number;
  canSelectEstimator: boolean;
  onSelectEstimator: (sel: number) => void;
}

const MAX_ROWS = 200;
const NOISE_WINDOW_SEC = 2;
const ESTIMATORS = [
  { id: 0, label: "Frekuensi", key: "rpmFreq" },
  { id: 1, label: "Periode", key: "rpmPeriod" },
  { id: 2, label: "M/T", key: "rpmMt" },
] as const;

interface Snapshot {
  rows: TelemetrySample[];
  noise: (number | null)[];
  link: LinkStats;
}

function stdDev(values: number[]): number | null {
  if (values.length < 2) return null;
  const mean = values.reduce((a, b) => a + b, 0) / values.length;
  const variance =
    values.reduce((a, b) => a + (b - mean) * (b - mean), 0) / (values.length - 1);
  return Math.sqrt(variance);
}

function fmt(value: number | undefined | null, digits: number): string {
  return value == null || !Number.isFinite(value) ? "–" : value.toFixed(digits);
}

function takeSnapshot(samples: TelemetrySample[], link: LinkStats): Snapshot {
  const rows = samples.slice(-MAX_ROWS).reverse();
  const latest = rows[0];
  const recent = latest
    ? rows.filter((s) => s.elapsedSec >= latest.elapsedSec - NOISE_WINDOW_SEC)
    : [];
  const noise = ESTIMATORS.map((est) =>
    stdDev(
      recent
        .map((s) => s[est.key])
        .filter((v): v is number => typeof v === "number")
    )
  );
  return { rows, noise, link: { ...link } };
}

/**
 * Tabel RPM terhadap waktu (baris terbaru di atas) + perbandingan tiga estimator RPM
 * dan statistik integritas link serial.
 */
export const DataTablePanel = React.memo(function DataTablePanel({
  samplesRef,
  telemetryVersionRef,
  linkStatsRef,
  estimatorSel,
  canSelectEstimator,
  onSelectEstimator,
}: DataTablePanelProps) {
  const [snap, setSnap] = useState<Snapshot>(() =>
    takeSnapshot(samplesRef.current ?? [], linkStatsRef.current ?? EMPTY_LINK)
  );

  useEffect(() => {
    let lastVersion = -1;
    const id = setInterval(() => {
      const version = telemetryVersionRef.current ?? 0;
      if (version === lastVersion) return;
      lastVersion = version;
      setSnap(takeSnapshot(samplesRef.current ?? [], linkStatsRef.current ?? EMPTY_LINK));
    }, 250);
    return () => clearInterval(id);
  }, [samplesRef, telemetryVersionRef, linkStatsRef]);

  const { rows, noise, link } = snap;
  const hasEstimators = rows.some((s) => s.rpmMt !== undefined);

  return (
    <div className="panel-isolated flex flex-col gap-2 px-4 py-2.5">
      <div className="flex flex-wrap items-center justify-between gap-x-4 gap-y-1.5 text-xs">
        <span className="font-medium text-foreground">Tabel RPM terhadap waktu</span>

        <div className="flex flex-wrap items-center gap-x-3 gap-y-1 text-muted-foreground">
          <span>Umpan balik PID:</span>
          {ESTIMATORS.map((est, i) => (
            <button
              key={est.id}
              type="button"
              disabled={!canSelectEstimator || !hasEstimators}
              onClick={() => onSelectEstimator(est.id)}
              aria-pressed={estimatorSel === est.id}
              title={`Simpangan baku ${NOISE_WINDOW_SEC} s terakhir`}
              className={`rounded-sm border px-2 py-0.5 font-mono tabular-nums disabled:opacity-50 ${
                estimatorSel === est.id && hasEstimators
                  ? "border-foreground text-foreground"
                  : "border-border"
              }`}
            >
              {est.label} σ={fmt(noise[i], 2)}
            </button>
          ))}
        </div>

        <div className="flex flex-wrap items-center gap-x-3 font-mono tabular-nums text-muted-foreground">
          <span>frame {link.frames}</span>
          <span>hilang {link.lostFrames}</span>
          <span>CRC salah {link.crcErrors}</span>
          <span>NAK {link.naks}</span>
        </div>
      </div>

      {rows.length === 0 ? (
        <div className="rounded-sm border border-dashed border-border px-3 py-2 text-xs text-muted-foreground">
          Belum ada data telemetri.
        </div>
      ) : (
        <div className="max-h-56 overflow-auto">
          <table className="w-full border-collapse text-right font-mono text-xs tabular-nums">
            <thead className="sticky top-0 bg-[var(--bg-surface)] text-muted-foreground">
              <tr className="border-b border-border">
                <th className="py-1 pr-3 text-left font-medium">t (s)</th>
                <th className="py-1 pr-3 font-medium">Setpoint</th>
                <th className="py-1 pr-3 font-medium">RPM</th>
                <th className="py-1 pr-3 font-medium">Error</th>
                <th className="py-1 pr-3 font-medium">PWM</th>
                <th className="py-1 pr-3 font-medium">RPM frek.</th>
                <th className="py-1 pr-3 font-medium">RPM periode</th>
                <th className="py-1 pr-3 font-medium">RPM M/T</th>
                <th className="py-1 pr-3 font-medium">V</th>
                <th className="py-1 font-medium">I (A)</th>
              </tr>
            </thead>
            <tbody>
              {rows.map((s) => (
                <tr key={s.timestampMs} className="border-b border-border/50">
                  <td className="py-0.5 pr-3 text-left">{s.elapsedSec.toFixed(2)}</td>
                  <td className="py-0.5 pr-3">{s.setpoint.toFixed(0)}</td>
                  <td className="py-0.5 pr-3 text-foreground">{s.rpm.toFixed(1)}</td>
                  <td className="py-0.5 pr-3">{s.error.toFixed(1)}</td>
                  <td className="py-0.5 pr-3">{s.pwm}</td>
                  <td className="py-0.5 pr-3">{fmt(s.rpmFreq, 1)}</td>
                  <td className="py-0.5 pr-3">{fmt(s.rpmPeriod, 1)}</td>
                  <td className="py-0.5 pr-3">{fmt(s.rpmMt, 1)}</td>
                  <td className="py-0.5 pr-3">{s.voltage.toFixed(2)}</td>
                  <td className="py-0.5">{s.currentAmp.toFixed(2)}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </div>
  );
});

const EMPTY_LINK: LinkStats = { frames: 0, lostFrames: 0, crcErrors: 0, naks: 0 };
