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

#pragma once

#include <fftw3.h>
#include <memory>
#include <vector>

class FFT {
public:
  explicit FFT(int length);
  ~FFT();
  FFT(const FFT &) = delete;
  FFT &operator=(const FFT &) = delete;

  int bins() const { return m_FFTLength / 2 + 1; }
  void Impulse2Freq(float *imp, float *out);
  // Full complex magnitude for offline consumers; legacy real output is unchanged.
  void Impulse2Magnitude(float *imp, float *out);

private:
  const int m_FFTLength;
#ifndef __FFTWFLOAT__
  std::vector<double> m_In;
  std::unique_ptr<fftw_complex[]> m_Spectrum;
  fftw_plan m_Plan;
#else
  std::vector<float> m_In;
  std::unique_ptr<fftwf_complex[]> m_Spectrum;
  fftwf_plan m_Plan;
#endif
};
