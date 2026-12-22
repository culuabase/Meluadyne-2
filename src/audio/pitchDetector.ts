import { AudioAnalysisResult, PitchContourPoint, PitchNote } from '../types/pitch';
import { freqToMidi, MIDI_MAX, MIDI_MIN } from '../utils/musicTheory';

interface FramePitch {
  time: number;
  freq: number;
  midi: number;
  rms: number;
  confidence: number;
  zcr: number;
}

/**
 * Downmix any AudioBuffer to a mono Float32Array.
 */
export function extractMonoChannel(buffer: AudioBuffer): Float32Array {
  const { numberOfChannels, length } = buffer;
  if (numberOfChannels === 1) {
    return new Float32Array(buffer.getChannelData(0));
  }
  const mono = new Float32Array(length);
  for (let ch = 0; ch < numberOfChannels; ch++) {
    const data = buffer.getChannelData(ch);
    for (let i = 0; i < length; i++) {
      mono[i] += data[i];
    }
  }
  const inv = 1 / numberOfChannels;
  for (let i = 0; i < length; i++) {
    mono[i] *= inv;
  }
  return mono;
}

/**
 * Real YIN pitch estimation for a single frame (zero external dependencies).
 */
function detectYinPitch(
  samples: Float32Array,
  startOffset: number,
  windowSize: number,
  sampleRate: number,
  minFreq = 75,
  maxFreq = 1050,
  threshold = 0.16
): { freq: number; confidence: number } {
  const minLag = Math.max(2, Math.floor(sampleRate / maxFreq));
  const maxLag = Math.min(Math.floor(windowSize / 2) - 1, Math.floor(sampleRate / minFreq));
  if (maxLag <= minLag) return { freq: 0, confidence: 0 };

  const diff = new Float32Array(maxLag + 1);
  const cmndf = new Float32Array(maxLag + 1);
  cmndf[0] = 1;

  // Step 1: Squared difference function (decimated lightly for speed at high sample rates)
  const stride = sampleRate > 32000 ? 2 : 1;
  let runningSum = 0;
  for (let tau = 1; tau <= maxLag; tau++) {
    let sum = 0;
    const limit = windowSize - tau;
    for (let i = 0; i < limit; i += stride) {
      const idx = startOffset + i;
      const d = samples[idx] - samples[idx + tau];
      sum += d * d;
    }
    diff[tau] = sum;
    runningSum += sum;
    cmndf[tau] = runningSum > 1e-12 ? (sum * tau) / runningSum : 1;
  }

  // Step 2: Absolute threshold search for first local dip below threshold
  let tauEstimate = -1;
  let globalMinTau = minLag;
  let globalMinVal = cmndf[minLag];

  for (let tau = minLag; tau <= maxLag; tau++) {
    if (cmndf[tau] < globalMinVal) {
      globalMinVal = cmndf[tau];
      globalMinTau = tau;
    }
    if (cmndf[tau] < threshold) {
      while (tau + 1 <= maxLag && cmndf[tau + 1] < cmndf[tau]) {
        tau++;
      }
      tauEstimate = tau;
      break;
    }
  }

  if (tauEstimate === -1) {
    if (globalMinVal < 0.45) {
      tauEstimate = globalMinTau;
    } else {
      return { freq: 0, confidence: Math.max(0, 1 - globalMinVal) };
    }
  }

  // Step 3: Parabolic interpolation for sub-sample frequency precision
  let refinedTau = tauEstimate;
  if (tauEstimate > 0 && tauEstimate < maxLag) {
    const s0 = cmndf[tauEstimate - 1];
    const s1 = cmndf[tauEstimate];
    const s2 = cmndf[tauEstimate + 1];
    const denom = 2 * (2 * s1 - s2 - s0);
    if (Math.abs(denom) > 1e-8) {
      refinedTau = tauEstimate + (s2 - s0) / denom;
    }
  }

  const freq = refinedTau > 0 ? sampleRate / refinedTau : 0;
  const confidence = Math.max(0, Math.min(1, 1 - cmndf[tauEstimate]));
  return { freq, confidence };
}

function median(values: number[]): number {
  if (values.length === 0) return 0;
  const sorted = [...values].sort((a, b) => a - b);
  const mid = Math.floor(sorted.length / 2);
  return sorted.length % 2 === 0 ? (sorted[mid - 1] + sorted[mid]) / 2 : sorted[mid];
}

function buildWaveformPeaks(
  samples: Float32Array,
  sampleRate: number,
  startSec: number,
  endSec: number,
  buckets: number
): number[] {
  const startIdx = Math.max(0, Math.floor(startSec * sampleRate));
  const endIdx = Math.min(samples.length, Math.floor(endSec * sampleRate));
  const len = Math.max(1, endIdx - startIdx);
  const peaks: number[] = new Array(buckets);
  const step = len / buckets;

  for (let b = 0; b < buckets; b++) {
    const bStart = startIdx + Math.floor(b * step);
    const bEnd = Math.min(endIdx, startIdx + Math.ceil((b + 1) * step));
    let maxAbs = 0;
    for (let i = bStart; i < bEnd; i++) {
      const v = Math.abs(samples[i]);
      if (v > maxAbs) maxAbs = v;
    }
    peaks[b] = maxAbs;
  }
  return peaks;
}

/**
 * Computes PitchNote contour + waveform peaks for any note slice (also used when splitting a note).
 */
export function recomputeNoteSlice(
  sourceNote: PitchNote,
  splitOrigTime: number,
  _samples: Float32Array,
  _sampleRate: number
): [PitchNote, PitchNote] {
  const ratio =
    (splitOrigTime - sourceNote.origStart) / Math.max(0.001, sourceNote.origEnd - sourceNote.origStart);
  const clampedRatio = Math.max(0.08, Math.min(0.92, ratio));
  const clampedOrigSplit =
    sourceNote.origStart + (sourceNote.origEnd - sourceNote.origStart) * clampedRatio;
  const splitTimelineTime = sourceNote.start + (sourceNote.end - sourceNote.start) * clampedRatio;

  const sampleContourAt = (t: number): { origDelta: number; amp: number } => {
    const c = sourceNote.contour;
    if (!c || c.length === 0) return { origDelta: 0, amp: 0.6 };
    if (t <= c[0].t) return { origDelta: c[0].origDelta, amp: c[0].amp };
    if (t >= c[c.length - 1].t) {
      return { origDelta: c[c.length - 1].origDelta, amp: c[c.length - 1].amp };
    }
    for (let i = 0; i + 1 < c.length; i++) {
      if (t >= c[i].t && t <= c[i + 1].t) {
        const frac = (t - c[i].t) / Math.max(1e-6, c[i + 1].t - c[i].t);
        return {
          origDelta: c[i].origDelta + (c[i + 1].origDelta - c[i].origDelta) * frac,
          amp: c[i].amp + (c[i + 1].amp - c[i].amp) * frac,
        };
      }
    }
    return { origDelta: c[c.length - 1].origDelta, amp: c[c.length - 1].amp };
  };

  const slicePeaks = (tStart: number, tEnd: number, buckets: number): number[] => {
    const src = sourceNote.waveformPeaks;
    if (!src || src.length === 0) return new Array(buckets).fill(0.6);
    if (src.length === 1) return new Array(buckets).fill(src[0]);
    const out: number[] = new Array(buckets);
    for (let b = 0; b < buckets; b++) {
      const u = buckets > 1 ? b / (buckets - 1) : 0;
      const t = tStart + (tEnd - tStart) * u;
      const fIdx = Math.max(0, Math.min(src.length - 1, t * (src.length - 1)));
      const i0 = Math.floor(fIdx);
      const i1 = Math.min(src.length - 1, i0 + 1);
      const frac = fIdx - i0;
      out[b] = src[i0] * (1 - frac) + src[i1] * frac;
    }
    return out;
  };

  const boundaryPt = sampleContourAt(clampedRatio);

  const makeHalf = (isLeft: boolean): PitchNote => {
    const origStart = isLeft ? sourceNote.origStart : clampedOrigSplit;
    const origEnd = isLeft ? clampedOrigSplit : sourceNote.origEnd;
    const start = isLeft ? sourceNote.start : splitTimelineTime;
    const end = isLeft ? splitTimelineTime : sourceNote.end;
    const span = isLeft ? clampedRatio : 1 - clampedRatio;

    const rawFiltered = sourceNote.contour
      .filter((pt) => (isLeft ? pt.t < clampedRatio : pt.t > clampedRatio))
      .map((pt) => ({
        t: isLeft ? pt.t / span : (pt.t - clampedRatio) / span,
        origDelta: pt.origDelta,
        amp: pt.amp,
      }));

    if (isLeft) {
      rawFiltered.push({ t: 1, origDelta: boundaryPt.origDelta, amp: boundaryPt.amp });
    } else {
      rawFiltered.unshift({ t: 0, origDelta: boundaryPt.origDelta, amp: boundaryPt.amp });
    }

    const avgDelta =
      rawFiltered.length > 0
        ? rawFiltered.reduce((acc, p) => acc + p.origDelta, 0) / rawFiltered.length
        : 0;

    const origMidi = sourceNote.origMidi + avgDelta;
    const normalizedContour: PitchContourPoint[] =
      rawFiltered.length >= 2
        ? rawFiltered.map((p) => ({
            t: p.t,
            origDelta: Math.max(-6.0, Math.min(6.0, p.origDelta - avgDelta)),
            amp: p.amp,
          }))
        : [
            { t: 0, origDelta: 0, amp: 0.6 },
            { t: 1, origDelta: 0, amp: 0.6 },
          ];

    const buckets = Math.max(16, Math.min(72, Math.round((end - start) * 70)));
    const waveformPeaks = isLeft
      ? slicePeaks(0, clampedRatio, buckets)
      : slicePeaks(clampedRatio, 1, buckets);

    let customCurve = undefined;
    if (sourceNote.customCurve && sourceNote.customCurve.length >= 2) {
      const sorted = [...sourceNote.customCurve].sort((a, b) => a.t - b.t);
      const t0 = isLeft ? 0 : clampedRatio;
      const t1 = isLeft ? clampedRatio : 1;
      const cSpan = Math.max(0.01, t1 - t0);
      const evalCos = (tNorm: number): number | null => {
        if (tNorm < sorted[0].t || tNorm > sorted[sorted.length - 1].t) return null;
        for (let i = 0; i < sorted.length - 1; i++) {
          const a = sorted[i];
          const b = sorted[i + 1];
          if (tNorm >= a.t && tNorm <= b.t) {
            const u = (tNorm - a.t) / Math.max(1e-5, b.t - a.t);
            const s = 0.5 - 0.5 * Math.cos(u * Math.PI);
            return a.offset + (b.offset - a.offset) * s;
          }
        }
        return sorted[sorted.length - 1].offset;
      };
      const sliced: Array<{ t: number; offset: number }> = [];
      const b0 = evalCos(t0);
      const b1 = evalCos(t1);
      if (b0 !== null) {
        sliced.push({ t: 0, offset: Number(Math.max(-6, Math.min(6, b0 - avgDelta)).toFixed(3)) });
      }
      for (const nd of sorted) {
        if (nd.t <= t0 + 0.005 || nd.t >= t1 - 0.005) continue;
        const nt = Math.max(0, Math.min(1, (nd.t - t0) / cSpan));
        sliced.push({
          t: Number(nt.toFixed(4)),
          offset: Number(Math.max(-6, Math.min(6, nd.offset - avgDelta)).toFixed(3)),
        });
      }
      if (b1 !== null) {
        sliced.push({ t: 1, offset: Number(Math.max(-6, Math.min(6, b1 - avgDelta)).toFixed(3)) });
      }
      if (sliced.length >= 2) customCurve = sliced;
    }

    let sibilantMask: number[] | undefined = undefined;
    if (sourceNote.sibilantMask && sourceNote.sibilantMask.length > 0) {
      const srcM = sourceNote.sibilantMask;
      const t0 = isLeft ? 0 : clampedRatio;
      const t1 = isLeft ? clampedRatio : 1;
      sibilantMask = new Array<number>(buckets);
      for (let b = 0; b < buckets; b++) {
        const u = buckets > 1 ? b / (buckets - 1) : 0;
        const t = t0 + (t1 - t0) * u;
        const fIdx = Math.max(0, Math.min(srcM.length - 1, t * (srcM.length - 1)));
        const i0 = Math.floor(fIdx);
        const i1 = Math.min(srcM.length - 1, i0 + 1);
        const frac = fIdx - i0;
        sibilantMask[b] = srcM[i0] * (1 - frac) + srcM[i1] * frac;
      }
    }

    return {
      ...sourceNote,
      id: `${sourceNote.id}_${isLeft ? 'a' : 'b'}_${Math.floor(Math.random() * 10000)}`,
      origStart,
      origEnd,
      start,
      end,
      origMidi,
      targetMidi: sourceNote.targetMidi + avgDelta,
      contour: normalizedContour,
      waveformPeaks,
      sibilantMask,
      customCurve,
    };
  };

  return [makeHalf(true), makeHalf(false)];
}

/**
 * Full offline monophonic vocal analysis producing Melodyne-style note blobs.
 */
export function analyzeMonoSamples(
  mono: Float32Array,
  sampleRate: number,
  duration: number,
  onProgress?: (pct: number) => void
): AudioAnalysisResult {

  // 1. Pre-filtering strictly on analysis buffers (NEVER alters playback audio!):
  //    60 Hz HPF removes DC/rumble; 1350 Hz 2-pole Butterworth LPF removes sibilance & upper harmonics causing +12st spikes.
  const nLen = mono.length;
  const hp = new Float32Array(nLen);
  const hpR = Math.exp((-2 * Math.PI * 60) / sampleRate);
  let prevIn = nLen > 0 ? mono[0] : 0;
  let prevOut = 0;
  for (let i = 0; i < nLen; i++) {
    const x = Number.isFinite(mono[i]) ? mono[i] : 0;
    const y = x - prevIn + hpR * prevOut;
    prevIn = x;
    prevOut = y;
    hp[i] = y;
  }

  const lpCutoff = Math.min(1100, sampleRate * 0.22);
  const w0 = (2 * Math.PI * lpCutoff) / sampleRate;
  const cosW = Math.cos(w0);
  const alphaLP = Math.sin(w0) / (2 * 0.70710678);
  const a0 = 1 + alphaLP;
  const b0 = ((1 - cosW) * 0.5) / a0;
  const b1 = (1 - cosW) / a0;
  const b2 = b0;
  const a1 = (-2 * cosW) / a0;
  const a2 = (1 - alphaLP) / a0;

  const clean = new Float32Array(nLen);
  let x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  for (let i = 0; i < nLen; i++) {
    const x0 = hp[i];
    const y0 = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x0;
    y2 = y1; y1 = y0;
    clean[i] = y0;
  }
  x1 = x2 = y1 = y2 = 0;
  for (let i = 0; i < nLen; i++) {
    const x0 = clean[i];
    const y0 = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x0;
    y2 = y1; y1 = y0;
    clean[i] = y0;
  }

  // Analysis-only 2-pole 2800 Hz Butterworth HPF for Melodyne 5 sibilant/breath detection
  const hfCutoff = Math.min(2800, sampleRate * 0.42);
  const wH = (2 * Math.PI * hfCutoff) / sampleRate;
  const cosH = Math.cos(wH);
  const alphaHP = Math.sin(wH) / (2 * 0.70710678);
  const ha0 = 1 + alphaHP;
  const hb0 = ((1 + cosH) * 0.5) / ha0;
  const hb1 = -(1 + cosH) / ha0;
  const hb2 = hb0;
  const ha1 = (-2 * cosH) / ha0;
  const ha2 = (1 - alphaHP) / ha0;

  const hf = new Float32Array(nLen);
  x1 = x2 = y1 = y2 = 0;
  for (let i = 0; i < nLen; i++) {
    const x0 = hp[i];
    const y0 = hb0 * x0 + hb1 * x1 + hb2 * x2 - ha1 * y1 - ha2 * y2;
    x2 = x1; x1 = x0;
    y2 = y1; y1 = y0;
    hf[i] = y0;
  }

  const hopSize = Math.max(64, Math.round(sampleRate * 0.005));
  const windowSize = Math.min(2400, Math.max(1024, Math.round(sampleRate * 0.04)));
  const minLag = Math.max(2, Math.floor(sampleRate / 1050));
  const maxLag = Math.min(Math.floor(windowSize / 2) - 1, Math.floor(sampleRate / 72));
  const corrWin = Math.floor(windowSize / 2);
  const stride = sampleRate > 64000 ? 4 : sampleRate > 32000 ? 2 : 1;
  const MAX_CAND = 4;

  interface Cand {
    midi: number;
    clarity: number;
  }
  interface TrackFrame extends FramePitch {
    lpRms: number;
    hfRms: number;
    maxClarity: number;
    cands: Cand[];
  }

  const frames: TrackFrame[] = [];
  const activeRms: number[] = [];
  let maxRms = 0;

  for (let offset = 0; offset + windowSize < nLen; offset += hopSize) {
    let sumSqHp = 0;
    let sumSqLp = 0;
    let sumSqHf = 0;
    let zcrCount = 0;
    let prev = hp[offset];
    for (let i = 0; i < windowSize; i++) {
      const sh = hp[offset + i];
      const sl = clean[offset + i];
      const sf = hf[offset + i];
      sumSqHp += sh * sh;
      sumSqLp += sl * sl;
      sumSqHf += sf * sf;
      if ((sh >= 0 && prev < 0) || (sh < 0 && prev >= 0)) zcrCount++;
      prev = sh;
    }
    const rms = Math.sqrt(sumSqHp / windowSize);
    const lpRms = Math.sqrt(sumSqLp / windowSize);
    const hfRms = Math.sqrt(sumSqHf / windowSize);
    if (rms > maxRms) maxRms = rms;
    if (lpRms > 0.00003) activeRms.push(lpRms);
    frames.push({
      time: (offset + windowSize * 0.5) / sampleRate,
      freq: 0,
      midi: 0,
      rms,
      lpRms,
      hfRms,
      maxClarity: 0,
      confidence: 0,
      zcr: zcrCount / windowSize,
      cands: [],
    });
  }

  if (frames.length === 0) {
    if (onProgress) onProgress(100);
    return { notes: [], duration, sampleRate, peaks: buildWaveformPeaks(mono, sampleRate, 0, duration, 480) };
  }

  const absMinRms = 0.00005;
  let rmsThreshold = Math.max(absMinRms, maxRms * 0.0018);
  if (activeRms.length >= 12) {
    activeRms.sort((a, b) => a - b);
    const floorEst = activeRms[Math.floor(activeRms.length * 0.1)];
    rmsThreshold = Math.max(absMinRms, Math.min(Math.max(absMinRms, maxRms * 0.0055), floorEst * 0.25));
  }
  const hissGuardRms = Math.max(0.003, maxRms * 0.025);
  const startRms = rmsThreshold * 0.72;
  const sustainRms = rmsThreshold * 0.42;

  const cmndf = new Float32Array(maxLag + 2);
  const winBuf = new Float32Array(windowSize);
  const regSamples: number[] = [];

  const totalFrames = frames.length;
  const progressStep = Math.max(1, Math.floor(totalFrames / 20));
  for (let fi = 0; fi < totalFrames; fi++) {
    const f = frames[fi];
    const gateRms = Math.max(f.lpRms, f.rms * 0.65);
    if (gateRms >= sustainRms && !(f.rms < hissGuardRms && f.zcr >= 0.23) && f.lpRms >= 0.00003) {
      const offset = fi * hopSize;
      const invRms = 1 / Math.max(f.lpRms, 1e-7);
      for (let i = 0; i < windowSize; i++) winBuf[i] = clean[offset + i] * invRms;

      cmndf[0] = 1;
      let runningSum = 0;
      for (let tau = 1; tau <= maxLag; tau++) {
        let sum = 0;
        for (let i = 0; i < corrWin; i += stride) {
          const d = winBuf[i] - winBuf[i + tau];
          sum += d * d;
        }
        runningSum += sum;
        cmndf[tau] = runningSum > 1e-12 ? (sum * tau) / runningSum : 1;
      }

      const maxDip = f.rms < hissGuardRms ? 0.36 : 0.4;
      const mins: Array<{ midi: number; val: number }> = [];
      for (let tau = minLag + 1; tau < maxLag; tau++) {
        const v = cmndf[tau];
        if (v < maxDip && v <= cmndf[tau - 1] && v <= cmndf[tau + 1]) {
          let refined = tau;
          const s0 = cmndf[tau - 1];
          const s2 = cmndf[tau + 1];
          const denom = 2 * (2 * v - s2 - s0);
          if (Math.abs(denom) > 1e-6) {
            refined += Math.max(-0.5, Math.min(0.5, (s2 - s0) / denom));
          }
          if (refined > 0) {
            const hz = sampleRate / refined;
            if (hz >= 72 && hz <= 1050) {
              const midi = freqToMidi(hz);
              if (midi >= MIDI_MIN - 2 && midi <= MIDI_MAX + 2) {
                mins.push({ midi, val: v });
              }
            }
          }
        }
      }

      mins.sort((a, b) => a.val - b.val);
      for (let k = 0; k < mins.length && f.cands.length < MAX_CAND; k++) {
        if (!f.cands.some((c) => Math.abs(c.midi - mins[k].midi) < 0.45)) {
          f.cands.push({ midi: mins[k].midi, clarity: Math.max(0, Math.min(1, 1 - mins[k].val)) });
        }
      }
      if (f.cands.length > 0) {
        f.maxClarity = f.cands[0].clarity;
        if (f.cands[0].clarity >= 0.84 && f.rms >= maxRms * 0.04) {
          regSamples.push(f.cands[0].midi);
        }
      }
    }
    if (onProgress && (fi + 1) % progressStep === 0) {
      onProgress(Math.min(90, Math.round(((fi + 1) / totalFrames) * 90)));
    }
  }

  const hasRegister = regSamples.length >= 16;
  const regMidi = hasRegister ? median(regSamples) : 56;

  // Viterbi DP across frames for globally smooth, octave-consistent fundamental tracking
  const K_STATES = MAX_CAND + 1;
  const K_UNVOICED = MAX_CAND;
  let dpPrev = new Float32Array(K_STATES);
  let dpCurr = new Float32Array(K_STATES);
  const backPtr = new Int8Array(totalFrames * K_STATES);
  backPtr.fill(K_UNVOICED);

  for (let i = 0; i < totalFrames; i++) {
    const f = frames[i];
    const unvoicedScore = f.rms < hissGuardRms ? 1.3 : 1.12;
    if (i === 0 || (f.cands.length === 0 && frames[i - 1].cands.length === 0)) {
      for (let s = 0; s < K_STATES; s++) {
        if (s < f.cands.length) {
          const rd = hasRegister ? Math.abs(f.cands[s].midi - regMidi) : 0;
          dpCurr[s] = f.cands[s].clarity * 2.25 - (rd > 7.5 ? (rd - 7.5) * 0.09 : 0);
        } else {
          dpCurr[s] = s === K_UNVOICED ? unvoicedScore : -1e9;
        }
        backPtr[i * K_STATES + s] = K_UNVOICED;
      }
      const tmp = dpPrev; dpPrev = dpCurr; dpCurr = tmp;
      continue;
    }

    const pf = frames[i - 1];
    for (let s = 0; s < K_STATES; s++) {
      let emit = -1e9;
      if (s < f.cands.length) {
        let regPen = 0;
        if (hasRegister && f.cands[s].midi - regMidi > 7.5) regPen = (f.cands[s].midi - regMidi - 7.5) * 0.1;
        else if (hasRegister && regMidi - f.cands[s].midi > 9) regPen = (regMidi - f.cands[s].midi - 9) * 0.07;
        let lowBias = 0;
        if (s > 0) {
          const drop = f.cands[0].midi - f.cands[s].midi;
          const isSubHarm = Math.abs(drop - 12) < 1.3 || Math.abs(drop - 19) < 1.4;
          const closerToReg =
            !hasRegister || Math.abs(f.cands[s].midi - regMidi) <= Math.abs(f.cands[0].midi - regMidi) + 1.5;
          if (isSubHarm && closerToReg && f.cands[s].clarity >= f.cands[0].clarity - 0.18) {
            lowBias = 0.34;
          }
        }
        emit = f.cands[s].clarity * 2.25 + lowBias - regPen;
      } else if (s === K_UNVOICED) {
        emit = unvoicedScore;
      } else {
        dpCurr[s] = -1e9;
        backPtr[i * K_STATES + s] = K_UNVOICED;
        continue;
      }

      let bestScore = -1e18;
      let bestPrev = K_UNVOICED;
      for (let p = 0; p < K_STATES; p++) {
        if (p < K_UNVOICED && p >= pf.cands.length) continue;
        let trans = 0;
        if (p < K_UNVOICED && s < K_UNVOICED) {
          const d = Math.abs(f.cands[s].midi - pf.cands[p].midi);
          if (d <= 0.65) trans = 0;
          else if (d <= 2.0) trans = 0.08 * (d - 0.65);
          else if (d <= 7.5) trans = 0.11 + 0.14 * (d - 2.0);
          else trans = 1.15 + 0.22 * (d - 7.5);
        } else if (p !== s) {
          trans = 0.28;
        }
        const candScore = dpPrev[p] - trans + emit;
        if (candScore > bestScore) {
          bestScore = candScore;
          bestPrev = p;
        }
      }
      dpCurr[s] = bestScore;
      backPtr[i * K_STATES + s] = bestPrev;
    }
    const tmp = dpPrev; dpPrev = dpCurr; dpCurr = tmp;
  }

  let curState = K_UNVOICED;
  let bestEndScore = -1e18;
  for (let s = 0; s < K_STATES; s++) {
    if (dpPrev[s] > bestEndScore) {
      bestEndScore = dpPrev[s];
      curState = s;
    }
  }
  for (let i = totalFrames - 1; i >= 0; i--) {
    const f = frames[i];
    if (curState >= 0 && curState < f.cands.length) {
      f.midi = f.cands[curState].midi;
      f.confidence = f.cands[curState].clarity;
      f.freq = 440 * Math.pow(2, (f.midi - 69) / 12);
    } else {
      f.midi = 0;
      f.confidence = 0;
      f.freq = 0;
    }
    curState = backPtr[i * K_STATES + Math.max(0, Math.min(K_STATES - 1, curState))];
  }

  // Pass 1: Wide ±6 octave-fold (12st/24st) + isolated jump repair
  const smoothedMidi = frames.map((f) => f.midi);
  for (let i = 0; i < totalFrames; i++) {
    if (frames[i].midi === 0) continue;
    const neighbors: number[] = [];
    for (let k = -6; k <= 6; k++) {
      if (k === 0) continue;
      const idx = i + k;
      if (idx >= 0 && idx < totalFrames && frames[idx].midi > 0) neighbors.push(frames[idx].midi);
    }
    if (neighbors.length >= 3) {
      const med = median(neighbors);
      const diff = frames[i].midi - med;
      if (diff > 20.5 && Math.abs(diff - 24) < 3.0) smoothedMidi[i] = frames[i].midi - 24;
      else if (diff < -20.5 && Math.abs(diff + 24) < 3.0) smoothedMidi[i] = frames[i].midi + 24;
      else if (diff > 8.5 && Math.abs(diff - 12) < 2.6) smoothedMidi[i] = frames[i].midi - 12;
      else if (diff < -8.5 && Math.abs(diff + 12) < 2.6) smoothedMidi[i] = frames[i].midi + 12;
      else if (Math.abs(diff) > 4.5) smoothedMidi[i] = med;
    }
  }
  for (let i = 0; i < totalFrames; i++) frames[i].midi = smoothedMidi[i];

  // Pass 2: 5-tap outlier spike killer (preserves vibrato & smooth vocal scoops)
  for (let i = 0; i < totalFrames; i++) {
    if (frames[i].midi === 0) continue;
    const neighbors: number[] = [];
    for (let k = -2; k <= 2; k++) {
      const idx = i + k;
      if (idx >= 0 && idx < totalFrames && frames[idx].midi > 0) neighbors.push(frames[idx].midi);
    }
    if (neighbors.length >= 3) {
      const med = median(neighbors);
      if (Math.abs(frames[i].midi - med) > 1.6) smoothedMidi[i] = med;
    }
  }
  for (let i = 0; i < totalFrames; i++) frames[i].midi = smoothedMidi[i];

  // Segment contiguous voiced frames into discrete Note Blobs with edge spike trimming
  const rawSegments: Array<{ seg: TrackFrame[]; avgClarity: number; peakRms: number }> = [];
  let current: TrackFrame[] = [];
  let gapFrames = 0;
  let jumpConfirm = 0;

  const commitSegment = () => {
    let segPeakRms = 0;
    let claritySum = 0;
    for (const f of current) {
      if (f.rms > segPeakRms) segPeakRms = f.rms;
      claritySum += f.confidence;
    }
    const avgClarity = current.length > 0 ? claritySum / current.length : 0;
    const minSegFrames = segPeakRms < maxRms * 0.015 ? 7 : 5;
    if (current.length >= minSegFrames && !(segPeakRms < maxRms * 0.025 && avgClarity < 0.56)) {
      const b0 = Math.min(current.length - 1, Math.floor(current.length * 0.16));
      const b1 = Math.max(b0 + 1, Math.floor(current.length * 0.86));
      const bodyMed = median(current.slice(b0, b1).map((x) => x.midi));
      let lo = 0;
      let hi = current.length;
      let t = 0;
      while (t < 4 && hi - lo > minSegFrames && Math.abs(current[lo].midi - bodyMed) > 1.9) { lo++; t++; }
      t = 0;
      while (t < 4 && hi - lo > minSegFrames && Math.abs(current[hi - 1].midi - bodyMed) > 1.9) { hi--; t++; }
      if (hi - lo >= minSegFrames && !(segPeakRms < maxRms * 0.03 && avgClarity < 0.6)) {
        rawSegments.push({ seg: current.slice(lo, hi), avgClarity, peakRms: segPeakRms });
      }
    }
    current = [];
    gapFrames = 0;
    jumpConfirm = 0;
  };

  for (let i = 0; i < totalFrames; i++) {
    const f = frames[i];
    const activeFloor = current.length === 0 ? startRms : sustainRms;
    const gateRms = Math.max(f.lpRms, f.rms * 0.65);
    if (f.midi > 0 && gateRms >= activeFloor) {
      if (current.length === 0) {
        current.push(f);
        gapFrames = 0;
        jumpConfirm = 0;
      } else {
        const tail = current.slice(-14).map((x) => x.midi);
        const recentPitch = median(tail);
        if (Math.abs(f.midi - recentPitch) > 0.92 && current.length >= 12) {
          jumpConfirm++;
          if (jumpConfirm >= 4) {
            const carry: TrackFrame[] = [];
            const popCount = Math.min(3, current.length);
            for (let p = 0; p < popCount; p++) {
              if (Math.abs(current[current.length - 1].midi - recentPitch) > 0.85) {
                carry.push(current.pop()!);
              } else {
                break;
              }
            }
            carry.reverse();
            commitSegment();
            current = [...carry, f];
            jumpConfirm = 0;
          } else {
            current.push(f);
          }
        } else {
          jumpConfirm = 0;
          current.push(f);
          gapFrames = 0;
        }
      }
    } else if (current.length > 0) {
      gapFrames++;
      if (gapFrames > 18) commitSegment();
    }
  }
  commitSegment();

  // Convert raw segments into rich Melodyne PitchNote blobs
  const rawNotes: Array<{ note: PitchNote; avgClarity: number; peakRms: number }> = rawSegments.map(({ seg, avgClarity, peakRms }, idx) => {
    const trimStart = Math.min(seg.length - 1, Math.floor(seg.length * 0.14));
    const trimEnd = Math.max(trimStart + 1, Math.floor(seg.length * 0.88));
    const stableMidis = seg.slice(trimStart, trimEnd).map((s) => s.midi);
    const origMidi = median(stableMidis);

    const origStart = Math.max(0, seg[0].time - 0.015);
    const origEnd = Math.min(duration, seg[seg.length - 1].time + 0.02);
    const maxSegRms = Math.max(0.00008, ...seg.map((s) => s.rms));

    const contourStep = Math.max(1, Math.floor(seg.length / 240));
    const rawDeltas: number[] = [];
    const rawIndices: number[] = [];
    for (let i = 0; i < seg.length; i += contourStep) {
      rawIndices.push(i);
      rawDeltas.push(Math.max(-5.0, Math.min(5.0, seg[i].midi - origMidi)));
    }
    if (rawIndices.length > 0 && rawIndices[rawIndices.length - 1] < seg.length - 1) {
      rawIndices.push(seg.length - 1);
      rawDeltas.push(Math.max(-5.0, Math.min(5.0, seg[seg.length - 1].midi - origMidi)));
    }

    // 1) 7-tap median outlier killer
    const medDeltas = rawDeltas.map((v, k) => {
      const w: number[] = [];
      for (let d = -3; d <= 3; d++) {
        const j = k + d;
        if (j >= 0 && j < rawDeltas.length) w.push(rawDeltas[j]);
      }
      const m7 = median(w);
      return Math.abs(v - m7) > 0.95 ? m7 : v;
    });

    // 2) Edge spike suppression (prevents sharp plosive flicks right at note start/end)
    const nPts = medDeltas.length;
    const edgeN = Math.max(2, Math.min(7, Math.floor(nPts / 6)));
    if (nPts > 2) {
      const leftRef = medDeltas[Math.min(nPts - 1, edgeN)];
      const rightRef = medDeltas[Math.max(0, nPts - 1 - edgeN)];
      for (let i = 0; i < edgeN; i++) {
        const diff = medDeltas[i] - leftRef;
        if (Math.abs(diff) > 1.6) medDeltas[i] = leftRef + Math.max(-1.6, Math.min(1.6, diff)) * 0.65;
      }
      for (let i = 0; i < edgeN; i++) {
        const ri = nPts - 1 - i;
        const diff = medDeltas[ri] - rightRef;
        if (Math.abs(diff) > 1.6) medDeltas[ri] = rightRef + Math.max(-1.6, Math.min(1.6, diff)) * 0.65;
      }
    }

    // 3) Time-calibrated Melodyne-style zero-phase Gaussian smoothing (sigma ~18ms)
    const dtSec = Math.max(0.002, (origEnd - origStart) / Math.max(1, nPts - 1));
    const sigmaPts = 0.018 / dtSec;
    const passes = Math.max(4, Math.min(22, Math.round((sigmaPts * sigmaPts) / 0.44)));
    let bufA = [...medDeltas];
    let bufB = new Array<number>(nPts).fill(0);
    for (let pass = 0; pass < passes; pass++) {
      for (let k = 0; k < nPts; k++) {
        const p0 = bufA[Math.max(0, k - 1)];
        const p1 = bufA[k];
        const p2 = bufA[Math.min(nPts - 1, k + 1)];
        bufB[k] = p0 * 0.22 + p1 * 0.56 + p2 * 0.22;
      }
      const tmp = bufA; bufA = bufB; bufB = tmp;
    }

    const contour: PitchContourPoint[] = rawIndices.map((segIdx, k) => {
      const t = seg.length > 1 ? segIdx / (seg.length - 1) : 0;
      let v = bufA[k];
      if (Math.abs(v) > 3.2) {
        const sgn = v >= 0 ? 1 : -1;
        v = sgn * (3.2 + 1.6 * Math.tanh((Math.abs(v) - 3.2) / 1.6));
      }
      return {
        t,
        origDelta: Math.max(-4.8, Math.min(4.8, v)),
        amp: Math.min(1, seg[segIdx].rms / maxSegRms),
      };
    });

    const buckets = Math.max(20, Math.min(72, Math.round((origEnd - origStart) * 70)));
    const waveformPeaks = buildWaveformPeaks(mono, sampleRate, origStart, origEnd, buckets);
    let notePeakMax = 0;
    for (const p of waveformPeaks) if (p > notePeakMax) notePeakMax = p;
    const normalizedPeaks =
      notePeakMax > 0.0001 ? waveformPeaks.map((p) => p / Math.max(notePeakMax, maxRms * 0.6)) : waveformPeaks;

    return {
      avgClarity,
      peakRms,
      note: {
        id: `note_${idx + 1}_${Math.round(origStart * 1000)}`,
        origStart,
        origEnd,
        start: origStart,
        end: origEnd,
        origMidi,
        targetMidi: origMidi,
        modulationPct: 100,
        driftPct: 100,
        formantShift: 0,
        gainDb: 0,
        transitionMs: 18,
        transitionSmoothPct: 0,
        isSibilant: false,
        contour,
        waveformPeaks: normalizedPeaks,
      },
    };
  });

  // Post-segmentation octave-stub & ghost-artifact repair
  const notes: PitchNote[] = [];
  for (let i = 0; i < rawNotes.length; i++) {
    const n = rawNotes[i].note;
    const durSec = n.end - n.start;
    const hasPrev = notes.length > 0 && n.start - notes[notes.length - 1].end < 0.16;
    const hasNext = i + 1 < rawNotes.length && rawNotes[i + 1].note.start - n.end < 0.16;
    if (durSec < 0.095 && !hasPrev && !hasNext && (rawNotes[i].avgClarity < 0.8 || rawNotes[i].peakRms < maxRms * 0.08)) {
      continue;
    }
    if (durSec < 0.18 && (hasPrev || hasNext)) {
      const refMidi =
        hasPrev && hasNext
          ? 0.5 * (notes[notes.length - 1].origMidi + rawNotes[i + 1].note.origMidi)
          : hasPrev
            ? notes[notes.length - 1].origMidi
            : rawNotes[i + 1].note.origMidi;
      const diff = n.origMidi - refMidi;
      const prevDur = hasPrev ? notes[notes.length - 1].end - notes[notes.length - 1].start : 0;
      const nextDur = hasNext ? rawNotes[i + 1].note.end - rawNotes[i + 1].note.start : 0;
      const neighborRms = Math.max(
        hasPrev ? rawNotes[Math.max(0, i - 1)].peakRms : 0,
        hasNext ? rawNotes[i + 1].peakRms : 0
      );
      if (diff > 9.0 && Math.abs(diff - 12) < 3.0) {
        n.origMidi -= 12;
        n.targetMidi -= 12;
      } else if (diff < -9.0 && Math.abs(diff + 12) < 3.0) {
        n.origMidi += 12;
        n.targetMidi += 12;
      } else if (
        durSec < 0.095 &&
        Math.abs(diff) > 5.0 &&
        (prevDur >= 0.2 || nextDur >= 0.2) &&
        (rawNotes[i].avgClarity < 0.84 || rawNotes[i].peakRms < neighborRms * 0.45)
      ) {
        continue;
      } else if (
        durSec < 0.095 &&
        hasPrev &&
        hasNext &&
        Math.abs(diff) > 4.0 &&
        Math.abs(notes[notes.length - 1].origMidi - rawNotes[i + 1].note.origMidi) > 4.0 &&
        (rawNotes[i].avgClarity < 0.88 || rawNotes[i].peakRms < neighborRms * 0.65)
      ) {
        continue;
      } else if (durSec < 0.085 && Math.abs(diff) > 7.0 && rawNotes[i].avgClarity < 0.82) {
        continue;
      }
    }
    notes.push(n);
  }

  notes.sort((a, b) => a.start - b.start);

  // Melodyne 5 Sibilant & Breath Detection:
  // - Classify every 5ms frame using >=2.8kHz HF/LF ratio, ZCR, and raw YIN clarity
  // - Attach contiguous leading (s/x/ch/t/h) & trailing sibilant wings onto voiced note blobs
  // - Emit unattached pure breath/hiss islands as standalone isSibilant = true blobs
  if (frames.length > 0 && maxRms > 0.0001) {
    const nFrames = frames.length;
    const sibFloorRms = Math.max(0.00022, maxRms * 0.0085);
    const breathFloorRms = Math.max(0.00018, maxRms * 0.006);

    const sibRaw = new Uint8Array(nFrames);
    const voicedMask = new Uint8Array(nFrames);
    for (const n of notes) {
      const f0 = Math.max(0, Math.min(nFrames - 1, Math.floor((n.start * sampleRate) / hopSize)));
      const f1 = Math.max(f0 + 1, Math.min(nFrames, Math.floor((n.end * sampleRate) / hopSize) + 1));
      for (let k = f0; k < f1; k++) voicedMask[k] = 1;
    }

    for (let k = 0; k < nFrames; k++) {
      if (voicedMask[k]) continue;
      const f = frames[k];
      const hfToLp = f.hfRms / Math.max(f.lpRms, 1e-6);
      const strongSib = f.rms >= sibFloorRms && (hfToLp >= 0.68 || f.zcr >= 0.17) && f.maxClarity < 0.72;
      const softBreath = f.rms >= breathFloorRms && f.hfRms >= f.rms * 0.22 && f.zcr >= 0.11 && f.maxClarity < 0.45;
      if (strongSib || softBreath) sibRaw[k] = 1;
    }

    // Morphological close (fill 1-frame gaps) + open (drop 1-frame blips)
    const sibFlag = new Uint8Array(sibRaw);
    for (let k = 1; k + 1 < nFrames; k++) {
      if (!sibRaw[k] && !voicedMask[k] && sibRaw[k - 1] && sibRaw[k + 1]) sibFlag[k] = 1;
    }
    for (let k = 1; k + 1 < nFrames; k++) {
      if (sibFlag[k] && !sibFlag[k - 1] && !sibFlag[k + 1]) sibFlag[k] = 0;
    }

    const claimed = new Uint8Array(voicedMask);
    const wings = notes.map((n) => {
      const vStart = Math.max(0, Math.min(nFrames - 1, Math.floor((n.start * sampleRate) / hopSize)));
      const vEnd = Math.max(vStart + 1, Math.min(nFrames, Math.floor((n.end * sampleRate) / hopSize)));
      return { fStart: vStart, fEnd: vEnd, vStart, vEnd };
    });

    for (let i = 0; i < notes.length; i++) {
      const leftLimit = i > 0 ? Math.floor((wings[i - 1].vEnd + wings[i].vStart) / 2) : 0;
      const rightLimit = i + 1 < notes.length ? Math.floor((wings[i].vEnd + wings[i + 1].vStart) / 2) : nFrames;

      let e0 = wings[i].vStart;
      let miss = 0;
      let step = 0;
      while (e0 > leftLimit && step < 36) {
        const cand = e0 - 1;
        if (voicedMask[cand]) break;
        if (sibFlag[cand]) {
          e0 = cand;
          miss = 0;
        } else if (++miss > 2) break;
        step++;
      }

      let e1 = wings[i].vEnd;
      miss = 0;
      step = 0;
      while (e1 < rightLimit && step < 44) {
        if (voicedMask[e1]) break;
        if (sibFlag[e1]) {
          e1++;
          miss = 0;
        } else if (++miss > 2) break;
        step++;
      }
      wings[i].fStart = e0;
      wings[i].fEnd = e1;
    }

    const halfWinSec = windowSize * 0.5 / sampleRate;
    for (let i = 0; i < notes.length; i++) {
      const n = notes[i];
      const wg = wings[i];
      const hasLead = wg.vStart > wg.fStart + 1;
      const hasTrail = wg.fEnd > wg.vEnd + 1;
      const totalWingFrames = Math.max(1, wg.fEnd - wg.fStart);
      const maskLen = Math.max(16, Math.min(72, totalWingFrames));
      n.sibilantMask = new Array<number>(maskLen).fill(0);

      // Detect internal unvoiced sibilant/breath frames swallowed at voiced note edges
      const isEdgeSibFrame = (fk: number): boolean => {
        const f = frames[fk];
        const hfToLp = f.hfRms / Math.max(f.lpRms, 1e-6);
        const hiss = f.rms >= sibFloorRms && (hfToLp >= 0.62 || f.zcr >= 0.16) && f.maxClarity < 0.72;
        const hfDom = f.rms >= breathFloorRms && f.hfRms >= f.rms * 0.48 && f.maxClarity < 0.68;
        return hiss || hfDom;
      };
      const vLenFrames = wg.vEnd > wg.vStart ? wg.vEnd - wg.vStart : 0;
      const maxEdgeScan = Math.min(28, Math.floor((vLenFrames * 2) / 5));
      let intLeadEnd = wg.vStart;
      let intMiss = 0;
      for (let s = 0; s < maxEdgeScan; s++) {
        const fk = wg.vStart + s;
        if (fk >= nFrames) break;
        if (isEdgeSibFrame(fk)) {
          intLeadEnd = fk + 1;
          intMiss = 0;
        } else if (++intMiss > 1) break;
      }
      let intTrailStart = wg.vEnd;
      intMiss = 0;
      for (let s = 0; s < maxEdgeScan; s++) {
        if (wg.vEnd <= s) break;
        const fk = wg.vEnd - 1 - s;
        if (fk <= intLeadEnd) break;
        if (isEdgeSibFrame(fk)) {
          intTrailStart = fk;
          intMiss = 0;
        } else if (++intMiss > 1) break;
      }
      const hasIntLead = intLeadEnd > wg.vStart + 1;
      const hasIntTrail = intTrailStart + 1 < wg.vEnd;

      if (!hasLead && !hasTrail) {
        if (hasIntLead || hasIntTrail) {
          const bSpan = Math.max(0.001, n.end - n.start);
          for (let m = 0; m < maskLen; m++) {
            const u = maskLen > 1 ? m / (maskLen - 1) : 0;
            const tSec = n.start + u * bSpan;
            const fk = Math.max(0, Math.min(nFrames - 1, Math.floor((tSec * sampleRate) / hopSize)));
            if ((hasIntLead && fk < intLeadEnd) || (hasIntTrail && fk >= intTrailStart)) {
              n.sibilantMask[m] = 1;
            }
          }
        }
        continue;
      }

      for (let k = wg.fStart; k < wg.fEnd; k++) claimed[k] = 1;

      const vStartSec = n.start;
      const vEndSec = n.end;
      const newStart = hasLead ? Math.max(0, frames[wg.fStart].time - halfWinSec) : n.start;
      const newEnd = hasTrail ? Math.min(duration, frames[Math.min(nFrames - 1, wg.fEnd - 1)].time + halfWinSec) : n.end;
      const newSpan = Math.max(0.001, newEnd - newStart);
      const vSpan = Math.max(0.001, vEndSec - vStartSec);

      let maxPeakRms = 0.00008;
      for (let k = wg.fStart; k < wg.fEnd; k++) {
        if (frames[k].rms > maxPeakRms) maxPeakRms = frames[k].rms;
      }

      const rawEnv = new Array<number>(maskLen).fill(0.35);
      for (let m = 0; m < maskLen; m++) {
        const u = maskLen > 1 ? m / (maskLen - 1) : 0;
        const tSec = newStart + u * newSpan;
        const fk = Math.max(0, Math.min(nFrames - 1, Math.floor((tSec * sampleRate) / hopSize)));
        rawEnv[m] = Math.max(0.14, Math.min(1, frames[fk].rms / maxPeakRms));
        const inWing = tSec < vStartSec || tSec > vEndSec;
        const inIntEdge = (hasIntLead && fk >= wg.vStart && fk < intLeadEnd) || (hasIntTrail && fk >= intTrailStart && fk < wg.vEnd);
        n.sibilantMask[m] = inWing || inIntEdge ? 1 : 0;
      }
      n.waveformPeaks = rawEnv.map((_, m) => {
        const e0 = rawEnv[m > 0 ? m - 1 : m];
        const e1 = rawEnv[m];
        const e2 = rawEnv[m + 1 < maskLen ? m + 1 : m];
        return 0.22 * e0 + 0.56 * e1 + 0.22 * e2;
      });

      if (n.contour.length >= 2) {
        const oldCont = n.contour;
        const newContLen = Math.max(16, Math.min(240, totalWingFrames));
        const remapped: PitchContourPoint[] = [];
        for (let c = 0; c < newContLen; c++) {
          const u = newContLen > 1 ? c / (newContLen - 1) : 0;
          const tSec = newStart + u * newSpan;
          const vu = Math.max(0, Math.min(1, (tSec - vStartSec) / vSpan));
          const pos = vu * (oldCont.length - 1);
          const i0 = Math.floor(pos);
          const i1 = Math.min(oldCont.length - 1, i0 + 1);
          const frac = pos - i0;
          remapped.push({
            t: u,
            origDelta: oldCont[i0].origDelta * (1 - frac) + oldCont[i1].origDelta * frac,
            amp: oldCont[i0].amp * (1 - frac) + oldCont[i1].amp * frac,
          });
        }
        n.contour = remapped;
      }

      n.start = newStart;
      n.end = newEnd;
      n.origStart = newStart;
      n.origEnd = newEnd;
    }

    // Standalone pure breath / sibilant islands (>= 50ms, <= 700ms)
    let k = 0;
    let sibIdx = 1;
    while (k < nFrames) {
      if (!sibFlag[k] || claimed[k]) {
        k++;
        continue;
      }
      const s0 = k;
      let islandPeak = 0;
      while (k < nFrames && sibFlag[k] && !claimed[k]) {
        if (frames[k].rms > islandPeak) islandPeak = frames[k].rms;
        k++;
      }
      const len = k - s0;
      if (len >= 10 && len <= 140 && islandPeak >= breathFloorRms * 1.25) {
        const sbStart = Math.max(0, frames[s0].time - halfWinSec);
        const sbEnd = Math.min(duration, frames[Math.min(nFrames - 1, k - 1)].time + halfWinSec);
        let laneMidi = hasRegister ? regMidi : 58;
        let bestDist = 30;
        for (const vb of notes) {
          if (vb.isSibilant || vb.end - vb.start < 0.1) continue;
          const d = Math.min(Math.abs(vb.start - sbEnd), Math.abs(sbStart - vb.end));
          if (d < bestDist) {
            bestDist = d;
            laneMidi = vb.origMidi;
          }
        }
        if (bestDist === 30) {
          for (const vb of notes) {
            if (vb.isSibilant) continue;
            const d = Math.min(Math.abs(vb.start - sbEnd), Math.abs(sbStart - vb.end));
            if (d < bestDist) {
              bestDist = d;
              laneMidi = vb.origMidi;
            }
          }
        }
        const eLen = Math.max(16, Math.min(48, len));
        const normRef = Math.max(islandPeak, maxRms * 0.45);
        const sbPeaks = Array.from({ length: eLen }, (_, m) => {
          const idx = s0 + Math.floor((m * (len - 1)) / Math.max(1, eLen - 1));
          return Math.max(0.16, Math.min(0.8, frames[idx].rms / Math.max(0.00008, normRef)));
        });
        notes.push({
          id: `sib_${sibIdx++}_${Math.round(sbStart * 1000)}`,
          origStart: sbStart,
          origEnd: sbEnd,
          start: sbStart,
          end: sbEnd,
          origMidi: laneMidi,
          targetMidi: laneMidi,
          modulationPct: 100,
          driftPct: 100,
          formantShift: 0,
          gainDb: 0,
          sibilantGainDb: 0,
          transitionMs: 18,
          transitionSmoothPct: 0,
          isSibilant: true,
          sibilantMask: new Array<number>(eLen).fill(1),
          contour: Array.from({ length: 16 }, (_, c) => ({ t: c / 15, origDelta: 0, amp: 0.5 })),
          waveformPeaks: sbPeaks,
        });
      }
    }
    notes.sort((a, b) => a.start - b.start);
  }

  // Stitch only genuinely connected syllables (<= 90ms) so quiet pauses stay clean
  for (let i = 0; i + 1 < notes.length; i++) {
    const a = notes[i];
    const b = notes[i + 1];
    const gap = b.start - a.end;
    if (gap <= 0.09) {
      const minSeam = a.start + 0.015;
      const maxSeam = Math.max(minSeam, b.end - 0.015);
      const seam = Math.max(minSeam, Math.min(maxSeam, (a.end + b.start) * 0.5));
      a.end = seam;
      a.origEnd = seam;
      b.start = seam;
      b.origStart = seam;
    }
  }

  // Compute global timeline waveform peaks for background reference strip
  const globalPeaks = buildWaveformPeaks(mono, sampleRate, 0, duration, 480);

  if (onProgress) onProgress(100);

  return {
    notes,
    duration,
    sampleRate,
    peaks: globalPeaks,
  };
}

/**
 * Full offline monophonic vocal analysis producing Melodyne-style note blobs.
 */
export function analyzeAudioBuffer(
  buffer: AudioBuffer,
  onProgress?: (pct: number) => void
): AudioAnalysisResult {
  const mono = extractMonoChannel(buffer);
  return analyzeMonoSamples(mono, buffer.sampleRate, buffer.duration, onProgress);
}
