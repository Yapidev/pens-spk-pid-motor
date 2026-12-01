import type { StepMetrics, TelemetrySample } from "@/types/telemetry";

/**
 * Ekspor rekaman data telemetri pengujian ke format .csv ramah Microsoft Excel
 * (menggunakan directive `sep=,` + CRLF agar otomatis terpisah ke kolom A, B, C...
 * baik di Windows regional Indonesia (id-ID) maupun internasional (en-US)).
 */
export function exportTelemetryCsv(
  samples: TelemetrySample[],
  metrics?: StepMetrics | null
): void {
  if (samples.length === 0) return;

  const hasEstimators = samples.some(
    (s) =>
      s.rpmFreq !== undefined ||
      s.rpmPeriod !== undefined ||
      s.rpmMt !== undefined
  );

  const headers = [
    "Waktu (ms)",
    "Detik (s)",
    "Setpoint (RPM)",
    "Aktual (RPM)",
    ...(hasEstimators ? ["RPM Frekuensi", "RPM Periode", "RPM M/T"] : []),
    "Error (RPM)",
    "PWM",
    "FF PWM",
    "Tegangan (V)",
    "Arus (A)",
    "Kp",
    "Ki",
    "Kd",
    "Mode",
    "Status",
    "2-DOF FF",
    "V-Comp",
    "I-Limit",
  ];

  // Baris pertama `sep=,` (tanpa BOM) dibaca otomatis oleh Microsoft Excel
  // agar kolom langsung terpisah rapi tanpa menumpuk di Kolom A pada regional id-ID.
  const lines: string[] = ["sep=,", headers.join(",")];

  for (const s of samples) {
    const runLabel =
      s.runState === 1
        ? "RUN"
        : s.runState === 2
          ? "ESTOP"
          : s.runState === 3
            ? "STALL"
            : "STOP";
    const row: Array<string | number> = [
      s.timestampMs,
      s.elapsedSec.toFixed(3),
      s.setpoint.toFixed(2),
      s.rpm.toFixed(2),
    ];
    if (hasEstimators) {
      row.push(
        s.rpmFreq?.toFixed(2) ?? "",
        s.rpmPeriod?.toFixed(2) ?? "",
        s.rpmMt?.toFixed(2) ?? ""
      );
    }
    row.push(
      s.error.toFixed(2),
      s.pwm,
      s.ffPwm.toFixed(1),
      s.voltage.toFixed(2),
      s.currentAmp.toFixed(2),
      s.kp.toFixed(3),
      s.ki.toFixed(3),
      s.kd.toFixed(3),
      s.mode === 1 ? "PID" : "OPEN_LOOP",
      runLabel,
      s.flags.ffEnabled ? "ON" : "OFF",
      s.flags.vcompEnabled ? "ON" : "OFF",
      s.flags.currentLimited ? "YA" : "TIDAK"
    );
    lines.push(row.join(","));
  }

  const now = new Date();
  const stamp = [
    now.getFullYear(),
    String(now.getMonth() + 1).padStart(2, "0"),
    String(now.getDate()).padStart(2, "0"),
    "_",
    String(now.getHours()).padStart(2, "0"),
    String(now.getMinutes()).padStart(2, "0"),
    String(now.getSeconds()).padStart(2, "0"),
  ].join("");

  const suffix =
    metrics?.hasStep && Math.abs(metrics.targetSetpoint) > 0
      ? `_SP${Math.round(metrics.targetSetpoint)}`
      : "";

  const blob = new Blob([lines.join("\r\n") + "\r\n"], {
    type: "text/csv;charset=utf-8;",
  });
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = `PENS_SPK_PID_${stamp}${suffix}.csv`;
  document.body.appendChild(link);
  link.click();
  document.body.removeChild(link);
  URL.revokeObjectURL(url);
}
