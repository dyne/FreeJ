// Copyright (C) 2005 Dave Griffiths
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.

#include <audio_fft.h>
#include "fftw_planner.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

std::mutex &fftw_planner_mutex()
{
  static std::mutex planner;
  return planner;
}

static int checked_length(int length)
{
  if (length <= 0)
    throw std::invalid_argument("FFT length must be positive");
  return length;
}

FFT::FFT(int length) : m_FFTLength(checked_length(length)), m_In(length),
#ifndef __FFTWFLOAT__
  m_Spectrum(new fftw_complex[bins()])
#else
  m_Spectrum(new fftwf_complex[bins()])
#endif
{
  std::lock_guard lock(fftw_planner_mutex());
#ifndef __FFTWFLOAT__
  m_Plan = fftw_plan_dft_r2c_1d(length, m_In.data(), m_Spectrum.get(), FFTW_ESTIMATE);
#else
  m_Plan = fftwf_plan_dft_r2c_1d(length, m_In.data(), m_Spectrum.get(), FFTW_ESTIMATE);
#endif
  if (!m_Plan)
    throw std::bad_alloc();
}

FFT::~FFT()
{
  std::lock_guard lock(fftw_planner_mutex());
#ifndef __FFTWFLOAT__
  fftw_destroy_plan(m_Plan);
#else
  fftwf_destroy_plan(m_Plan);
#endif
}

void FFT::Impulse2Freq(float *imp, float *out)
{
  std::copy_n(imp, m_FFTLength, m_In.begin());
#ifndef __FFTWFLOAT__
  fftw_execute(m_Plan);
#else
  fftwf_execute(m_Plan);
#endif
  for (int i = 0; i < bins(); ++i)
    out[i] = m_Spectrum[i][0];
}

void FFT::Impulse2Magnitude(float *imp, float *out)
{
  std::copy_n(imp, m_FFTLength, m_In.begin());
#ifndef __FFTWFLOAT__
  fftw_execute(m_Plan);
#else
  fftwf_execute(m_Plan);
#endif
  for (int i = 0; i < bins(); ++i)
    out[i] = std::hypot(m_Spectrum[i][0], m_Spectrum[i][1]);
}
