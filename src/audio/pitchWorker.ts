import { AudioAnalysisResult } from '../types/pitch';
import { analyzeMonoSamples } from './pitchDetector';

interface WorkerRequest {
  jobId: number;
  samples: ArrayBuffer;
  sampleRate: number;
  duration: number;
}

type WorkerResponse =
  | { type: 'progress'; jobId: number; pct: number }
  | { type: 'done'; jobId: number; result: AudioAnalysisResult }
  | { type: 'error'; jobId: number; message: string };

const ctx = self as unknown as {
  onmessage: ((ev: MessageEvent<WorkerRequest>) => void) | null;
  postMessage: (msg: WorkerResponse) => void;
};

ctx.onmessage = (ev: MessageEvent<WorkerRequest>) => {
  const { jobId, samples, sampleRate, duration } = ev.data;
  try {
    const mono = new Float32Array(samples);
    const result = analyzeMonoSamples(mono, sampleRate, duration, (pct) => {
      ctx.postMessage({ type: 'progress', jobId, pct });
    });
    ctx.postMessage({ type: 'done', jobId, result });
  } catch (err) {
    ctx.postMessage({
      type: 'error',
      jobId,
      message: err instanceof Error ? err.message : 'Pitch analysis failed',
    });
  }
};
