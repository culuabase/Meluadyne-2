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
    if (globalMinVal < 0.34) {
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
  samples: Float32Array,
  sampleRate: number
): [PitchNote, PitchNote] {
  const ratio =
    (splitOrigTime - sourceNote.origStart) / Math.max(0.001, sourceNote.origEnd - sourceNote.origStart);
  const clampedRatio = Math.max(0.08, Math.min(0.92, ratio));
  const splitTimelineTime = sourceNote.start + (sourceNote.end - sourceNote.start) * clampedRatio;

  const makeHalf = (isLeft: boolean): PitchNote => {
    const origStart = isLeft ? sourceNote.origStart : splitOrigTime;
    const origEnd = isLeft ? splitOrigTime : sourceNote.origEnd;
    const start = isLeft ? sourceNote.start : splitTimelineTime;
    const end = isLeft ? splitTimelineTime : sourceNote.end;

    const filtered = sourceNote.contour
      .filter((pt) => (isLeft ? pt.t <= clampedRatio : pt.t >= clampedRatio))
      .map((pt) => ({
        t: isLeft ? pt.t / clampedRatio : (pt.t - clampedRatio) / (1 - clampedRatio),
        origDelta: pt.origDelta,
        amp: pt.amp,
      }));

    const avgDelta =
      filtered.length > 0
        ? filtered.reduce((acc, p) => acc + p.origDelta, 0) / filtered.length
        : 0;

    const origMidi = sourceNote.origMidi + avgDelta;
    const normalizedContour: PitchContourPoint[] =
      filtered.length >= 2
        ? filtered.map((p) => ({
            t: p.t,
            origDelta: p.origDelta - avgDelta,
            amp: p.amp,
          }))
        : [
            { t: 0, origDelta: 0, amp: 0.5 },
            { t: 1, origDelta: 0, amp: 0.5 },
          ];

    const buckets = Math.max(16, Math.min(72, Math.round((end - start) * 60)));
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
      waveformPeaks: buildWaveformPeaks(samples, sampleRate, origStart, origEnd, buckets),
    };
  };

  return [makeHalf(true), makeHalf(false)];
}

/**
 * Full offline monophonic vocal analysis producing Melodyne-style note blobs.
 */
export function analyzeAudioBuffer(buffer: AudioBuffer): AudioAnalysisResult {
  const mono = extractMonoChannel(buffer);
  const sampleRate = buffer.sampleRate;
  const duration = buffer.duration;

  const hopSize = Math.round(sampleRate * 0.01); // 10ms hop
  const windowSize = Math.min(2048, Math.pow(2, Math.ceil(Math.log2(sampleRate * 0.032))));

  const frames: FramePitch[] = [];
  let maxRms = 0;

  for (let offset = 0; offset + windowSize < mono.length; offset += hopSize) {
    let sumSq = 0;
    let zcrCount = 0;
    let prev = mono[offset];
    for (let i = 0; i < windowSize; i++) {
      const s = mono[offset + i];
      sumSq += s * s;
      if ((s >= 0 && prev < 0) || (s < 0 && prev >= 0)) zcrCount++;
      prev = s;
    }
    const rms = Math.sqrt(sumSq / windowSize);
    if (rms > maxRms) maxRms = rms;
    frames.push({
      time: (offset + windowSize * 0.5) / sampleRate,
      freq: 0,
      midi: 0,
      rms,
      confidence: 0,
      zcr: zcrCount / windowSize,
    });
  }

  const rmsThreshold = Math.max(0.012, maxRms * 0.11);

  for (let i = 0; i < frames.length; i++) {
    const f = frames[i];
    if (f.rms < rmsThreshold) continue;
    const offset = i * hopSize;
    const res = detectYinPitch(mono, offset, windowSize, sampleRate);
    if (res.freq >= 75 && res.freq <= 1050 && res.confidence > 0.56) {
      const midi = freqToMidi(res.freq);
      if (midi >= MIDI_MIN - 2 && midi <= MIDI_MAX + 2) {
        f.freq = res.freq;
        f.midi = midi;
        f.confidence = res.confidence;
      }
    }
  }

  // Median-smooth isolated octave glitches over 5-frame window
  const smoothedMidi = frames.map((f) => f.midi);
  for (let i = 2; i < frames.length - 2; i++) {
    if (frames[i].midi === 0) continue;
    const neighbors: number[] = [];
    for (let k = -2; k <= 2; k++) {
      if (frames[i + k].midi > 0) neighbors.push(frames[i + k].midi);
    }
    if (neighbors.length >= 3) {
      const med = median(neighbors);
      if (Math.abs(frames[i].midi - med) > 4.5) {
        smoothedMidi[i] = med;
      }
    }
  }

  for (let i = 0; i < frames.length; i++) {
    frames[i].midi = smoothedMidi[i];
  }

  // Segment contiguous voiced frames into discrete Note Blobs
  const rawSegments: FramePitch[][] = [];
  let current: FramePitch[] = [];
  let gapFrames = 0;

  const commitSegment = () => {
    if (current.length >= 7) {
      rawSegments.push(current);
    }
    current = [];
    gapFrames = 0;
  };

  for (let i = 0; i < frames.length; i++) {
    const f = frames[i];
    if (f.midi > 0 && f.rms >= rmsThreshold) {
      if (current.length === 0) {
        current.push(f);
        gapFrames = 0;
      } else {
        // Compute recent median pitch to split legato note jumps
        const tail = current.slice(-6).map((x) => x.midi);
        const recentPitch = median(tail);
        const pitchJump = Math.abs(f.midi - recentPitch);

        if (pitchJump > 0.72 && current.length >= 8) {
          commitSegment();
          current.push(f);
        } else {
          current.push(f);
          gapFrames = 0;
        }
      }
    } else if (current.length > 0) {
      gapFrames++;
      if (gapFrames > 4) {
        commitSegment();
      }
    }
  }
  commitSegment();

  // Convert raw segments into rich Melodyne PitchNote blobs
  const notes: PitchNote[] = rawSegments.map((seg, idx) => {
    // Use middle 70% to compute stable pitch center (ignoring attack scoop)
    const trimStart = Math.min(seg.length - 1, Math.floor(seg.length * 0.12));
    const trimEnd = Math.max(trimStart + 1, Math.floor(seg.length * 0.92));
    const stableMidis = seg.slice(trimStart, trimEnd).map((s) => s.midi);
    const origMidi = median(stableMidis);

    const origStart = Math.max(0, seg[0].time - 0.015);
    const origEnd = Math.min(duration, seg[seg.length - 1].time + 0.02);
    const avgZcr = seg.reduce((acc, s) => acc + s.zcr, 0) / seg.length;
    const isSibilant = avgZcr > 0.18;

    const maxSegRms = Math.max(0.001, ...seg.map((s) => s.rms));

    // Sample up to 64 contour points for ultra-smooth red pitch squiggle rendering
    const contourStep = Math.max(1, Math.floor(seg.length / 64));
    const contour: PitchContourPoint[] = [];
    for (let i = 0; i < seg.length; i += contourStep) {
      const s = seg[i];
      const t = seg.length > 1 ? i / (seg.length - 1) : 0;
      contour.push({
        t,
        origDelta: Math.max(-2.5, Math.min(2.5, s.midi - origMidi)),
        amp: Math.min(1, s.rms / maxSegRms),
      });
    }
    if (contour.length > 0 && contour[contour.length - 1].t < 1) {
      const last = seg[seg.length - 1];
      contour.push({
        t: 1,
        origDelta: Math.max(-2.5, Math.min(2.5, last.midi - origMidi)),
        amp: Math.min(1, last.rms / maxSegRms),
      });
    }

    const buckets = Math.max(20, Math.min(72, Math.round((origEnd - origStart) * 70)));
    const waveformPeaks = buildWaveformPeaks(mono, sampleRate, origStart, origEnd, buckets);

    // Normalize waveform peaks slightly so visual amplitude stays clear
    let notePeakMax = 0;
    for (const p of waveformPeaks) if (p > notePeakMax) notePeakMax = p;
    const normalizedPeaks =
      notePeakMax > 0.001 ? waveformPeaks.map((p) => p / Math.max(notePeakMax, maxRms * 0.6)) : waveformPeaks;

    return {
      id: `note_${idx + 1}_${Math.round(origStart * 1000)}`,
      origStart,
      origEnd,
      start: origStart,
      end: origEnd,
      origMidi,
      targetMidi: origMidi, // Start unedited — user snaps/drags like Melodyne!
      modulationPct: 100,
      driftPct: 100,
      formantShift: 0,
      gainDb: 0,
      transitionMs: 22,
      isSibilant,
      contour,
      waveformPeaks: normalizedPeaks,
    };
  });

  // Compute global timeline waveform peaks for background reference strip
  const globalPeaks = buildWaveformPeaks(mono, sampleRate, 0, duration, 480);

  return {
    notes,
    duration,
    sampleRate,
    peaks: globalPeaks,
  };
}
