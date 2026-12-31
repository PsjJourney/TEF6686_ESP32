#pragma once

#include <math.h>
#include <stdint.h>

namespace LiveRF {

// Forward, unnormalised transform shared with the MPX analyser. n must be a power of two.
inline void Fft(float *re, float *im, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      float x = re[i]; re[i] = re[j]; re[j] = x;
      x = im[i]; im[i] = im[j]; im[j] = x;
    }
  }
  for (int half = 1; half < n; half <<= 1) {
    const float angle = 3.14159265358979323846f / half;
    const float stepRe = cosf(angle), stepIm = -sinf(angle);
    float wRe = 1, wIm = 0;
    for (int k = 0; k < half; k++) {
      for (int a = k; a < n; a += 2 * half) {
        const int b = a + half;
        const float x = re[b] * wRe - im[b] * wIm, y = re[b] * wIm + im[b] * wRe;
        re[b] = re[a] - x;
        im[b] = im[a] - y;
        re[a] += x;
        im[a] += y;
      }
      const float next = wRe * stepRe - wIm * stepIm;
      wIm = wRe * stepIm + wIm * stepRe;
      wRe = next;
    }
  }
}

class IqSpectrum {
public:
  static constexpr int N = 256;

  // Input is signed I,Q pairs. Output runs from -Fs/2 through DC to Fs/2 - Fs/N.
  void compute(const int16_t *iq, bool inverted, uint8_t *out, bool halfBlock = false) {
    for (int i = 0; i < N; ++i) {
      if (halfBlock) {
        // Zero pad the 128-pair capture to 256 points. The Hann convolution
        // below uses every other bin so the window spans the actual input.
        re[i] = i < N/2 ? iq[2*i] : 0;
        im[i] = i < N/2 ? iq[2*i+1] : 0;
      } else {
        re[i] = iq[2*i];
        im[i] = iq[2*i+1];
      }
    }
    Fft(re, im, N);

    // A periodic Hann in time equals circular convolution with [-1,2,-1]/4
    // in frequency. Fold its coherent gain (1/2) into the full-scale reference.
    const int stride = halfBlock ? 2 : 1;
    const float full = 2.0f * (N/stride) * 32768.0f;
    for (int k = 0; k < N; ++k) {
      const int prev = (k + N - stride) & (N - 1);
      const int next = (k + stride) & (N - 1);
      const float i = 2.0f * re[k] - re[prev] - re[next];
      const float q = 2.0f * im[k] - im[prev] - im[next];
      const float power = (i * i + q * q) / (full * full);
      const int bin = ((inverted ? N - k : k) + N / 2) & (N - 1);

      // Half-dB steps from -127 dBFS to 0 dBFS. Reserve code 0 for missing data.
      if (power >= 1.0f) out[bin] = 255;
      else if (power <= 1.9952623e-13f) out[bin] = 1;
      else out[bin] = static_cast<uint8_t>(255.5f + 20.0f * log10f(power));
    }
  }

  // Sample the 128-pair observation more densely than the 318-pixel TFT.
  // Vary the cosine taper per frequency using the projection of the
  // adjacent DFT bins. At a peak this preserves the narrower main lobe
  // of a short rectangular window, with sidelobe rejection between peaks.
  static constexpr int detailBins = 2*N;
  void detail(const int16_t *iq,bool inverted,uint8_t *out,bool halfBlock) {
    const int M = detailBins, samples = halfBlock ? N/2 : N;
    const int stride = M/samples;
    for (int i=0;i<M;++i) {
      re[i] = i < samples ? iq[i*2] : 0;
      im[i] = i < samples ? iq[i*2+1] : 0;
    }
    Fft(re,im,M);
    const float scale = 32768.0f*samples;
    const float unit = 1.0f/(scale*scale);
    for (int k=0;k<M;++k) {
      const int left = (k+M-stride)&(M-1), right = (k+stride)&(M-1);
      const float a = re[left]+re[right], b = im[left]+im[right];
      const float denom = a*a+b*b;
      const float projection = denom > 0.0f ? (re[k]*a+im[k]*b)/denom : 0.0f;
      const float taper = projection<0 ? 0 : projection>0.5f ? 0.5f : projection;
      const float i = re[k]-taper*a, q = im[k]-taper*b;
      const float hi = re[k]-0.5f*a, hq = im[k]-0.5f*b;
      // Retain part of the Hann estimate to bound artificial nulls in noise.
      const float power = (0.85f*(i*i+q*q)+0.15f*(hi*hi+hq*hq))*unit;
      const int bin = ((inverted ? M-k : k)+M/2)&(M-1);
      if (power>=1.0f) out[bin]=255;
      else if (power<=1.9952623e-13f) out[bin]=1;
      else out[bin]=uint8_t(255.5f+20.0f*log10f(power));
    }
  }

private:
  float re[detailBins], im[detailBins];
};

} // namespace LiveRF
