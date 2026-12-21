import { CustomCurveNode, PitchNote, VibratoParams } from '../types/pitch';
import { clamp, dbToLinear } from '../utils/musicTheory';
import { extractMonoChannel } from './pitchDetector';

export const DEFAULT_VIBRATO_PARAMS: VibratoParams = {
  enabled: true,
  depthCents: 42,
  onsetPct: 38,
  rateHz: 5.5,
  naturalPct: 72,
  fadeInPct: 45,
  tailDropCents: -8,
};

export const VIBRATO_PRESETS: Array<{ id: string; label: string; params: VibratoParams }> = [
  {
    id: 'natural',
    label: 'Tự nhiên',
    params: { enabled: true, depthCents: 38, onsetPct: 42, rateHz: 5.4, naturalPct: 78, fadeInPct: 50, tailDropCents: -6 },
  },
  {
    id: 'ballad',
    label: 'Ballad',
    params: { enabled: true, depthCents: 54, onsetPct: 32, rateHz: 5.1, naturalPct: 85, fadeInPct: 62, tailDropCents: -14 },
  },
  {
    id: 'pop',
    label: 'Pop',
    params: { enabled: true, depthCents: 30, onsetPct: 48, rateHz: 6.0, naturalPct: 55, fadeInPct: 38, tailDropCents: 0 },
  },
  {
    id: 'rnb',
    label: 'R&B',
    params: { enabled: true, depthCents: 68, onsetPct: 26, rateHz: 6.4, naturalPct: 70, fadeInPct: 35, tailDropCents: -18 },
  },
  {
    id: 'off',
    label: 'Tắt rung',
    params: { enabled: false, depthCents: 0, onsetPct: 40, rateHz: 5.5, naturalPct: 50, fadeInPct: 45, tailDropCents: 0 },
  },
];

/** Deterministic hash seed from note ID so organic vibrato never flickers across frames */
function noteSeed(id: string): number {
  let h = 2166136261;
  for (let i = 0; i < id.length; i++) {
    h ^= id.charCodeAt(i);
    h = Math.imul(h, 16777619);
  }
  return (h >>> 0) / 4294967295;
}

/**
 * Evaluate synthesized tail vibrato offset (in semitones) at normalized position t [0..1].
 * Includes onset delay, smooth cosine fade-in, organic rate/amplitude jitter, and tail release drop.
 */
export function evaluateTailVibratoOffset(
  note: Pick<PitchNote, 'id' | 'start' | 'end' | 'vibrato'>,
  tNorm: number
): number {
  const vib = note.vibrato;
  if (!vib || !vib.enabled || (vib.depthCents <= 0.1 && Math.abs(vib.tailDropCents) <= 0.1)) {
    return 0;
  }

  const onset = clamp(vib.onsetPct / 100, 0, 0.92);
  if (tNorm <= onset) return 0;

  const span = Math.max(0.05, 1 - onset);
  const localT = clamp((tNorm - onset) / span, 0, 1);
  const noteDur = Math.max(0.12, note.end - note.start);
  const elapsedSec = localT * span * noteDur;
  const seed = noteSeed(note.id) * 6.283185;
  const nat = clamp(vib.naturalPct / 100, 0, 1);

  // Smooth S-curve fade-in envelope after onset
  const fadeFrac = clamp(vib.fadeInPct / 100, 0.04, 0.95);
  const rawIn = clamp(localT / fadeFrac, 0, 1);
  const fadeInEnv = 0.5 - 0.5 * Math.cos(rawIn * Math.PI);

  // Gentle vocal release taper on the very end of the note (prevents abrupt mechanical stop)
  const tailTaper = localT > 0.88 ? 1 - nat * 0.25 * ((localT - 0.88) / 0.12) : 1;

  // Natural human vibrato accelerates slightly after onset & adds subtle organic breath swell
  const rateMod = 1 + nat * (0.09 * (localT - 0.35) + 0.045 * Math.sin(elapsedSec * 2.1 + seed));
  const phase = 2 * Math.PI * vib.rateHz * elapsedSec * rateMod;
  const ampJitter = 1 + nat * 0.18 * Math.sin(elapsedSec * 3.1 + seed * 1.7);

  // Slight organic harmonic color so vibrato feels sung rather than pure synth sine
  const wave = Math.sin(phase) + nat * 0.09 * Math.sin(phase * 2 + 0.4);
  const vibSemitones = (vib.depthCents / 100) * fadeInEnv * tailTaper * ampJitter * wave;

  // Optional tail pitch fall-off / lift in final 28% of the note
  const dropStart = 0.62;
  let dropSemitones = 0;
  if (localT > dropStart && Math.abs(vib.tailDropCents) > 0.1) {
    const dt = (localT - dropStart) / (1 - dropStart);
    dropSemitones = (vib.tailDropCents / 100) * (dt * dt);
  }

  return vibSemitones + dropSemitones;
}

/**
 * Subtle vocal amplitude swell synced with tail vibrato (classic human diaphragm pulsing).
 */
export function evaluateVibratoAmpMod(note: PitchNote, tNorm: number): number {
  const vib = note.vibrato;
  if (!vib || !vib.enabled || vib.depthCents <= 1 || vib.naturalPct <= 1) return 1;
  const onset = clamp(vib.onsetPct / 100, 0, 0.92);
  if (tNorm <= onset) return 1;
  const span = Math.max(0.05, 1 - onset);
  const localT = clamp((tNorm - onset) / span, 0, 1);
  const noteDur = Math.max(0.12, note.end - note.start);
  const elapsedSec = localT * span * noteDur;
  const fadeFrac = clamp(vib.fadeInPct / 100, 0.04, 0.95);
  const fadeIn = clamp(localT / fadeFrac, 0, 1);
  const depthDb = clamp((vib.depthCents / 100) * 1.35 * (vib.naturalPct / 100), 0, 2.2) * fadeIn;
  return dbToLinear(depthDb * Math.sin(2 * Math.PI * vib.rateHz * elapsedSec + 0.35));
}

/**
 * Sample a Vovious-style custom curve at normalized note time tNorm.
 * Returns null if tNorm is outside the drawn segment.
 */
export function evaluateCustomCurveOffset(
  curve: CustomCurveNode[] | undefined,
  tNorm: number
): number | null {
  if (!curve || curve.length < 2) return null;
  const first = curve[0];
  const last = curve[curve.length - 1];
  if (tNorm < first.t || tNorm > last.t) return null;

  for (let i = 0; i < curve.length - 1; i++) {
    const a = curve[i];
    const b = curve[i + 1];
    if (tNorm >= a.t && tNorm <= b.t) {
      const span = Math.max(1e-5, b.t - a.t);
      const u = (tNorm - a.t) / span;
      // Smooth cosine ease gives crisp Vovious-style peaks/troughs with zero overshoot
      const s = 0.5 - 0.5 * Math.cos(u * Math.PI);
      return a.offset + (b.offset - a.offset) * s;
    }
  }
  return last.offset;
}

/**
 * Convert synthesized tail vibrato parameters directly into editable Vovious hollow circle nodes (peaks & troughs).
 */
export function bakeVibratoToCurveNodes(note: PitchNote, vibrato: VibratoParams): CustomCurveNode[] {
  const onset = clamp(vibrato.onsetPct / 100, 0, 0.88);
  const tempNote = { id: note.id, start: note.start, end: note.end, vibrato };
  const noteDur = Math.max(0.15, note.end - note.start);
  const spanSec = noteDur * (1 - onset);
  const halfCycles = Math.max(2, Math.min(24, Math.round(spanSec * vibrato.rateHz * 2)));

  const nodes: CustomCurveNode[] = [{ t: onset, offset: 0 }];
  // Place nodes at alternating peaks & troughs just like Vovious!
  for (let i = 1; i <= halfCycles; i++) {
    const frac = i / (halfCycles + 0.3);
    const t = clamp(onset + frac * (1 - onset), onset + 0.01, 0.99);
    const rawOffset = evaluateTailVibratoOffset(tempNote, t);
    // Keep nodes cleanly aligned to turning points
    nodes.push({ t, offset: Number(rawOffset.toFixed(3)) });
  }
  // Anchor end tail
  const endOffset = evaluateTailVibratoOffset(tempNote, 0.995);
  nodes.push({ t: 0.995, offset: Number(endOffset.toFixed(3)) });
  return nodes;
}

/**
 * Simplify a freehand drawn stroke across a note into crisp Vovious-style peak/trough circle nodes.
 */
export function simplifyFreehandCurveToNodes(
  rawPoints: CustomCurveNode[]
): CustomCurveNode[] {
  if (rawPoints.length <= 2) return rawPoints;
  // Sort by time and keep strictly increasing t
  const sorted = [...rawPoints].sort((a, b) => a.t - b.t);
  const dedup: CustomCurveNode[] = [sorted[0]];
  for (let i = 1; i < sorted.length; i++) {
    const prev = dedup[dedup.length - 1];
    if (sorted[i].t - prev.t >= 0.008) {
      dedup.push(sorted[i]);
    }
  }
  if (dedup.length <= 3) return dedup;

  // Preserve endpoints + local extrema (peaks/troughs) + evenly spaced pivots on long flat segments
  const result: CustomCurveNode[] = [dedup[0]];
  for (let i = 1; i < dedup.length - 1; i++) {
    const prev = dedup[i - 1];
    const curr = dedup[i];
    const next = dedup[i + 1];
    const lastKept = result[result.length - 1];
    const d1 = curr.offset - prev.offset;
    const d2 = next.offset - curr.offset;
    const isExtremum = (d1 >= 0 && d2 < 0) || (d1 <= 0 && d2 > 0);
    const sharpEnough =
      Math.abs(curr.offset - lastKept.offset) >= 0.07 ||
      curr.t - lastKept.t >= 0.065;

    if ((isExtremum && sharpEnough) || curr.t - lastKept.t >= 0.14) {
      result.push({
        t: clamp(curr.t, 0, 1),
        offset: Number(clamp(curr.offset, -4, 4).toFixed(3)),
      });
    }
  }
  const endPt = dedup[dedup.length - 1];
  if (endPt.t - result[result.length - 1].t > 0.01) {
    result.push({
      t: clamp(endPt.t, 0, 1),
      offset: Number(clamp(endPt.offset, -4, 4).toFixed(3)),
    });
  }
  return result.slice(0, 32);
}

/**
 * Compute smooth boundary pitch glide offset (semitones) between adjacent notes controlled by
 * `transitionSmoothPct` (0% = hard step jump, 50% = natural vocal slide, 100% = ultra-soft portamento).
 */
function evaluateBoundaryGlideSemitones(
  note: PitchNote,
  tNorm: number,
  prevNote?: PitchNote | null,
  nextNote?: PitchNote | null
): number {
  let glide = 0;

  // Incoming transition from previous adjacent note (controlled by note.transitionSmoothPct)
  if (prevNote && note.start - prevNote.end <= 0.28) {
    const smoothPct = clamp(note.transitionSmoothPct ?? 50, 0, 100);
    if (smoothPct > 1) {
      const span = 0.04 + (smoothPct / 100) * 0.34; // up to 38% of note onset
      if (tNorm < span) {
        const u = tNorm / span;
        const ease = 0.5 * (1 + Math.cos(u * Math.PI)); // 1 -> 0 smoothly
        const midPitch = (prevNote.targetMidi + note.targetMidi) * 0.5;
        glide += (midPitch - note.targetMidi) * ease;
      }
    }
  }

  // Outgoing transition into next adjacent note (controlled by nextNote.transitionSmoothPct)
  if (nextNote && nextNote.start - note.end <= 0.28) {
    const smoothPct = clamp(nextNote.transitionSmoothPct ?? 50, 0, 100);
    if (smoothPct > 1) {
      const span = 0.04 + (smoothPct / 100) * 0.34; // up to 38% of note tail
      if (tNorm > 1 - span) {
        const u = (1 - tNorm) / span;
        const ease = 0.5 * (1 + Math.cos(u * Math.PI)); // 1 -> 0 smoothly at end
        const midPitch = (note.targetMidi + nextNote.targetMidi) * 0.5;
        glide += (midPitch - note.targetMidi) * ease;
      }
    }
  }

  return glide;
}

/**
 * Sample the edited pitch offset (in semitones) at normalized position t [0..1] inside a note.
 * Blends original drift (low-frequency slope), vibrato modulation, synthesized tail vibrato,
 * adjacent note pitch-transition glide, and Vovious-style custom drawn curve overrides.
 */
export function evaluateNotePitchOffset(
  note: PitchNote,
  tNorm: number,
  prevNote?: PitchNote | null,
  nextNote?: PitchNote | null
): number {
  const contour = note.contour;
  const clampedT = clamp(tNorm, 0, 1);
  const glideOffset = evaluateBoundaryGlideSemitones(note, clampedT, prevNote, nextNote);

  if (!contour || contour.length === 0) {
    const customOff = evaluateCustomCurveOffset(note.customCurve, clampedT);
    if (customOff !== null) return customOff + glideOffset;
    return note.targetMidi - note.origMidi + evaluateTailVibratoOffset(note, clampedT) + glideOffset;
  }

  // Linear interpolation into origDelta contour
  const pos = clampedT * (contour.length - 1);
  const i0 = Math.floor(pos);
  const i1 = Math.min(contour.length - 1, i0 + 1);
  const frac = pos - i0;
  const origDelta = contour[i0].origDelta * (1 - frac) + contour[i1].origDelta * frac;

  const customOff = evaluateCustomCurveOffset(note.customCurve, clampedT);
  if (customOff !== null) {
    const desiredMidi = note.targetMidi + customOff + glideOffset;
    const origMidiAtT = note.origMidi + origDelta;
    return desiredMidi - origMidiAtT;
  }

  // Estimate slow drift component via wide moving average around i0
  const halfWin = Math.max(2, Math.floor(contour.length * 0.22));
  let sum = 0;
  let count = 0;
  for (let k = Math.max(0, i0 - halfWin); k <= Math.min(contour.length - 1, i0 + halfWin); k++) {
    sum += contour[k].origDelta;
    count++;
  }
  const slowDrift = count > 0 ? sum / count : 0;
  const fastMod = origDelta - slowDrift;

  const driftScale = note.driftPct / 100;
  const modScale = note.modulationPct / 100;
  const tailVib = evaluateTailVibratoOffset(note, clampedT);

  const desiredMidi = note.targetMidi + slowDrift * driftScale + fastMod * modScale + tailVib + glideOffset;
  const origMidiAtT = note.origMidi + origDelta;
  return desiredMidi - origMidiAtT;
}

/**
 * Compute absolute edited MIDI curve at tNorm for visual drawing inside the Melodyne blob.
 */
export function evaluateDisplayedMidi(
  note: PitchNote,
  tNorm: number,
  prevNote?: PitchNote | null,
  nextNote?: PitchNote | null
): number {
  const clampedT = clamp(tNorm, 0, 1);
  const glideOffset = evaluateBoundaryGlideSemitones(note, clampedT, prevNote, nextNote);
  const customOff = evaluateCustomCurveOffset(note.customCurve, clampedT);
  if (customOff !== null) {
    return note.targetMidi + customOff + glideOffset;
  }

  const contour = note.contour;
  if (!contour || contour.length === 0) {
    return note.targetMidi + evaluateTailVibratoOffset(note, clampedT) + glideOffset;
  }

  const pos = clampedT * (contour.length - 1);
  const i0 = Math.floor(pos);
  const i1 = Math.min(contour.length - 1, i0 + 1);
  const frac = pos - i0;
  const origDelta = contour[i0].origDelta * (1 - frac) + contour[i1].origDelta * frac;

  const halfWin = Math.max(2, Math.floor(contour.length * 0.22));
  let sum = 0;
  let count = 0;
  for (let k = Math.max(0, i0 - halfWin); k <= Math.min(contour.length - 1, i0 + halfWin); k++) {
    sum += contour[k].origDelta;
    count++;
  }
  const slowDrift = count > 0 ? sum / count : 0;
  const fastMod = origDelta - slowDrift;
  const tailVib = evaluateTailVibratoOffset(note, clampedT);

  return (
    note.targetMidi +
    slowDrift * (note.driftPct / 100) +
    fastMod * (note.modulationPct / 100) +
    tailVib +
    glideOffset
  );
}

/**
 * Simple cubic-ish linear sample lookup with bounds safety.
 */
function sampleLinear(data: Float32Array, index: number): number {
  if (index <= 0 || index >= data.length - 1) return 0;
  const i0 = Math.floor(index);
  const frac = index - i0;
  return data[i0] * (1 - frac) + data[i0 + 1] * frac;
}

/**
 * One-pole spectral tilt filter used to approximate vocal formant warmth/brightness shift offline.
 */
function applyFormantShiftInPlace(
  buf: Float32Array,
  sampleRate: number,
  formantSemitones: number
) {
  if (Math.abs(formantSemitones) < 0.05) return;
  const amt = clamp(formantSemitones / 12, -1, 1);
  // High-shelf / low-shelf style biquad tilt for bright (+) vs darker/deeper (-) resonance
  const cutoff = amt > 0 ? 1150 : 950;
  const w0 = (2 * Math.PI * cutoff) / sampleRate;
  const A = Math.pow(10, (amt * 5.5) / 20);
  const alpha = Math.sin(w0) / 2 * Math.sqrt(2);
  const cosw0 = Math.cos(w0);
  const sqrtA = Math.sqrt(A);

  const b0 = A * ((A + 1) + (A - 1) * cosw0 + 2 * sqrtA * alpha);
  const b1 = -2 * A * ((A - 1) + (A + 1) * cosw0);
  const b2 = A * ((A + 1) + (A - 1) * cosw0 - 2 * sqrtA * alpha);
  const a0 = (A + 1) - (A - 1) * cosw0 + 2 * sqrtA * alpha;
  const a1 = 2 * ((A - 1) - (A + 1) * cosw0);
  const a2 = (A + 1) - (A - 1) * cosw0 - 2 * sqrtA * alpha;

  const nb0 = b0 / a0;
  const nb1 = b1 / a0;
  const nb2 = b2 / a0;
  const na1 = a1 / a0;
  const na2 = a2 / a0;

  let x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  for (let i = 0; i < buf.length; i++) {
    const x0 = buf[i];
    const y0 = nb0 * x0 + nb1 * x1 + nb2 * x2 - na1 * y1 - na2 * y2;
    x2 = x1; x1 = x0;
    y2 = y1; y1 = y0;
    buf[i] = y0;
  }
}

/**
 * Duration-preserving Overlap-Add Granular Pitch Shifter (real-time-fast offline rendering).
 * Processes each edited PitchNote blob individually with its exact pitch contour, drift,
 * vibrato modulation, time stretch, formant resonance shift, and gain offset.
 */
export function renderEditedAudioBuffer(
  ctx: BaseAudioContext,
  sourceBuffer: AudioBuffer,
  notes: PitchNote[]
): AudioBuffer {
  const sr = sourceBuffer.sampleRate;
  const srcMono = extractMonoChannel(sourceBuffer);
  const maxNoteEnd = notes.reduce((m, n) => Math.max(m, n.end), sourceBuffer.duration);
  const outDuration = Math.max(sourceBuffer.duration, maxNoteEnd + 0.15);
  const outLen = Math.ceil(outDuration * sr);
  const outBuffer = ctx.createBuffer(1, outLen, sr);
  const out = outBuffer.getChannelData(0);

  // Copy unvoiced / gap regions softly from original so breaths stay intact
  const covered = new Uint8Array(Math.min(srcMono.length, outLen));
  for (const note of notes) {
    const s = Math.max(0, Math.floor(note.origStart * sr));
    const e = Math.min(covered.length, Math.floor(note.origEnd * sr));
    for (let i = s; i < e; i++) covered[i] = 1;
  }
  for (let i = 0; i < covered.length; i++) {
    if (!covered[i]) {
      out[i] = srcMono[i] * 0.92;
    }
  }

  // Hann-windowed Overlap-Add synthesis parameters
  const grainSize = Math.round(sr * 0.044); // 44ms vocal grain
  const hopOut = Math.round(grainSize * 0.25); // 75% overlap for silky smooth vocal texture
  const window = new Float32Array(grainSize);
  for (let i = 0; i < grainSize; i++) {
    window[i] = 0.5 * (1 - Math.cos((2 * Math.PI * i) / (grainSize - 1)));
  }

  const sortedNotes = [...notes].sort((a, b) => a.start - b.start);
  for (let nIdx = 0; nIdx < sortedNotes.length; nIdx++) {
    const note = sortedNotes[nIdx];
    const prevNote = nIdx > 0 ? sortedNotes[nIdx - 1] : null;
    const nextNote = nIdx < sortedNotes.length - 1 ? sortedNotes[nIdx + 1] : null;
    const origStartIdx = Math.max(0, Math.floor(note.origStart * sr));
    const origEndIdx = Math.min(srcMono.length, Math.floor(note.origEnd * sr));
    const origLen = Math.max(1, origEndIdx - origStartIdx);

    const outStartIdx = Math.max(0, Math.floor(note.start * sr));
    const outEndIdx = Math.min(outLen, Math.floor(note.end * sr));
    const noteOutLen = Math.max(1, outEndIdx - outStartIdx);

    const linearGain = dbToLinear(note.gainDb);
    const localBuf = new Float32Array(noteOutLen);
    const normBuf = new Float32Array(noteOutLen);

    // Dual-head phase-coherent overlap-add resampler
    for (let pos = 0; pos < noteOutLen; pos += hopOut) {
      const tNorm = noteOutLen > 1 ? pos / (noteOutLen - 1) : 0;
      const semitoneShift = evaluateNotePitchOffset(note, tNorm, prevNote, nextNote);
      const pitchRatio = note.isSibilant
        ? 1.0
        : Math.pow(2, clamp(semitoneShift, -24, 24) / 12);

      const srcCenter = origStartIdx + tNorm * origLen;

      for (let g = 0; g < grainSize; g++) {
        const destIdx = pos + g;
        if (destIdx >= noteOutLen) break;
        const win = window[g];
        const srcOffset = (g - grainSize * 0.5) * pitchRatio;
        const srcIdx = srcCenter + srcOffset;
        const sample = sampleLinear(srcMono, srcIdx);
        localBuf[destIdx] += sample * win;
        normBuf[destIdx] += win * win;
      }
    }

    for (let i = 0; i < noteOutLen; i++) {
      if (normBuf[i] > 1e-4) {
        localBuf[i] /= Math.sqrt(normBuf[i]);
      }
    }

    // Apply formant resonance shift if modified
    if (!note.isSibilant && Math.abs(note.formantShift) >= 0.05) {
      applyFormantShiftInPlace(localBuf, sr, note.formantShift);
    }

    // Smooth crossfade envelope + subtle natural vibrato amplitude swell
    const fadeSamples = Math.max(16, Math.min(Math.floor(noteOutLen * 0.25), Math.round((note.transitionMs / 1000) * sr)));
    for (let i = 0; i < noteOutLen; i++) {
      let env = 1;
      if (i < fadeSamples) env = i / fadeSamples;
      else if (i > noteOutLen - fadeSamples) env = (noteOutLen - i) / fadeSamples;
      const tNorm = noteOutLen > 1 ? i / (noteOutLen - 1) : 0;
      const vibAmp = !note.isSibilant && !note.customCurve ? evaluateVibratoAmpMod(note, tNorm) : 1;
      out[outStartIdx + i] += localBuf[i] * linearGain * env * vibAmp;
    }
  }

  // Gentle soft limiter to avoid digital clipping after positive note gain boosts
  for (let i = 0; i < outLen; i++) {
    const x = out[i];
    if (x > 0.96) out[i] = 0.96 + 0.04 * Math.tanh((x - 0.96) / 0.04);
    else if (x < -0.96) out[i] = -0.96 + 0.04 * Math.tanh((x + 0.96) / 0.04);
  }

  return outBuffer;
}

/**
 * Encode an AudioBuffer into a downloadable 16-bit or 24-bit PCM WAV Blob (100% offline).
 */
export function encodeAudioBufferToWav(
  buffer: AudioBuffer,
  bitDepth: 16 | 24 = 24
): Blob {
  const numChannels = buffer.numberOfChannels;
  const sampleRate = buffer.sampleRate;
  const length = buffer.length;
  const bytesPerSample = bitDepth / 8;
  const blockAlign = numChannels * bytesPerSample;
  const byteRate = sampleRate * blockAlign;
  const dataSize = length * blockAlign;
  const arrayBuffer = new ArrayBuffer(44 + dataSize);
  const view = new DataView(arrayBuffer);

  const writeStr = (offset: number, str: string) => {
    for (let i = 0; i < str.length; i++) {
      view.setUint8(offset + i, str.charCodeAt(i));
    }
  };

  writeStr(0, 'RIFF');
  view.setUint32(4, 36 + dataSize, true);
  writeStr(8, 'WAVE');
  writeStr(12, 'fmt ');
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true); // PCM
  view.setUint16(22, numChannels, true);
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, byteRate, true);
  view.setUint16(32, blockAlign, true);
  view.setUint16(34, bitDepth, true);
  writeStr(36, 'data');
  view.setUint32(40, dataSize, true);

  const channels: Float32Array[] = [];
  for (let ch = 0; ch < numChannels; ch++) {
    channels.push(buffer.getChannelData(ch));
  }

  let offset = 44;
  for (let i = 0; i < length; i++) {
    for (let ch = 0; ch < numChannels; ch++) {
      const s = clamp(channels[ch][i], -1, 1);
      if (bitDepth === 16) {
        const val = s < 0 ? s * 0x8000 : s * 0x7fff;
        view.setInt16(offset, val, true);
        offset += 2;
      } else {
        const intVal = Math.round(s < 0 ? s * 0x800000 : s * 0x7fffff);
        view.setUint8(offset, intVal & 0xff);
        view.setUint8(offset + 1, (intVal >> 8) & 0xff);
        view.setUint8(offset + 2, (intVal >> 16) & 0xff);
        offset += 3;
      }
    }
  }

  return new Blob([arrayBuffer], { type: 'audio/wav' });
}

/**
 * Audition a short warm reference tone (used when clicking piano keys or dragging notes).
 */
export function playReferenceTone(
  ctx: AudioContext,
  midi: number,
  durationSec = 0.28,
  volume = 0.16
) {
  const now = ctx.currentTime;
  const freq = 440 * Math.pow(2, (midi - 69) / 12);
  const osc = ctx.createOscillator();
  const sub = ctx.createOscillator();
  const gain = ctx.createGain();
  const filter = ctx.createBiquadFilter();

  osc.type = 'triangle';
  osc.frequency.setValueAtTime(freq, now);
  sub.type = 'sine';
  sub.frequency.setValueAtTime(freq * 2, now);

  filter.type = 'lowpass';
  filter.frequency.setValueAtTime(Math.min(2800, freq * 5), now);

  gain.gain.setValueAtTime(0.0001, now);
  gain.gain.exponentialRampToValueAtTime(volume, now + 0.015);
  gain.gain.exponentialRampToValueAtTime(0.0001, now + durationSec);

  const subGain = ctx.createGain();
  subGain.gain.value = 0.22;

  osc.connect(filter);
  sub.connect(subGain);
  subGain.connect(filter);
  filter.connect(gain);
  gain.connect(ctx.destination);

  osc.start(now);
  sub.start(now);
  osc.stop(now + durationSec + 0.02);
  sub.stop(now + durationSec + 0.02);
}
