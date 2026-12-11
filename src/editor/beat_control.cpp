#include "beat_control.h"
#include "analysis.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace freej_edit {
namespace {
double seconds_between(Rational a,Rational b) {
  // The difference between representable rational times need not itself fit
  // in Rational, especially for a fractional frame request near a beat.
  const auto numerator=__int128(b.num)*a.den-__int128(a.num)*b.den;
  return static_cast<long double>(numerator)/(static_cast<long double>(a.den)*b.den);
}

// Exact continuous first-order response to a linear target on this interval.
// A ramp can cross a lagging envelope once, switching attack and release.
double follow(double value,double target,double slope,double dt,const BeatMapping &m) {
  double gap=target-value;
  auto tau=gap==0 ? (slope<0 ? m.release:m.attack) : (gap<0 ? m.release:m.attack);
  if (tau==0) {
    value=target;
    gap=0;
    tau=slope<0 ? m.release:m.attack;
  } else if (gap*slope<0) {
    const auto cross=tau*std::log1p(-gap/(slope*tau));
    if (cross<dt) {
      target+=slope*cross;
      value=target;
      gap=0;
      dt-=cross;
      tau=slope<0 ? m.release:m.attack;
    }
  }
  if (tau==0) return target+slope*dt;
  const auto response=-std::expm1(-dt/tau);
  return value+gap*response+slope*(dt-tau*response);
}
}

double BeatControl::envelope(const Span &s,double elapsed) const {
  const auto &m=mapping_;
  const auto start=m.bias+m.gain*s.from;
  const auto slope=m.gain*(s.to-s.from)/seconds_between(s.begin,s.end);
  // A mapped ramp may enter and leave the target's clamped domain. Integrate
  // its constant and linear pieces in time order, even during a backward seek.
  std::array<double,4> stops{0,elapsed,elapsed,elapsed};
  if (slope!=0) {
    stops[1]=std::clamp((m.minimum-start)/slope,0.0,elapsed);
    stops[2]=std::clamp((m.maximum-start)/slope,0.0,elapsed);
    if (stops[2]<stops[1]) std::swap(stops[1],stops[2]);
  }
  double value=s.envelope;
  for (std::size_t n=1;n<stops.size();++n) {
    const auto a=stops[n-1],b=stops[n];
    if (a==b) continue;
    const auto midpoint=start+slope*(a+(b-a)*0.5);
    const auto active_slope=midpoint>m.minimum && midpoint<m.maximum ? slope:0.0;
    value=follow(value,std::clamp(start+slope*a,m.minimum,m.maximum),active_slope,b-a,m);
  }
  // An instantaneous attack or release also applies exactly at the step.
  const auto desired=std::clamp(start+slope*elapsed,m.minimum,m.maximum);
  if ((desired>=value ? m.attack:m.release)==0) return desired;
  return std::clamp(value,m.minimum,m.maximum);
}

BeatControl::BeatControl(const RecordedBeatIndex &index,BeatFeature feature,Rational pulse,
                         Rational finish,BeatMapping mapping):mapping_(mapping) {
  double initial=std::clamp(mapping.bias,mapping.minimum,mapping.maximum);
  auto append=[&](Rational begin,Rational end,double from,double to) {
    if (!(begin<end)) return;
    const auto &span=spans_.emplace_back(Span{begin,end,from,to,initial});
    if (mapping.attack || mapping.release) initial=envelope(span,seconds_between(begin,end));
  };
  pulse=Rational(std::int64_t((__int128(pulse.num)*index.rate+pulse.den/2)/pulse.den),index.rate);
  auto stamp=[&](std::size_t i) {return Rational(index.events[i].sample,index.rate);};
  append({},index.events.empty() ? finish:stamp(0),0,0);
  for (std::size_t i=0;i<index.events.size();++i) {
    const auto &beat=index.events[i];
    const auto begin=stamp(i),end=i+1<index.events.size() ? stamp(i+1):finish;
    const Rational period(std::llround(60.0*index.rate/beat.bpm),index.rate);
    const bool joined=i+1<index.events.size() && !(period*Rational(3,2)<end-begin);
    if (feature==BeatFeature::phase) append(begin,end,0,joined ? 1:0);
    else {
      auto stop=end;
      const auto level=feature==BeatFeature::pulse ? 1.0:beat.bpm;
      if (feature==BeatFeature::pulse) stop=std::min(end,begin+pulse);
      else if (!joined) stop=std::min(end,begin+period);
      append(begin,stop,level,level);
      append(stop,end,0,0);
    }
  }
}

BeatPoint BeatControl::at(Rational t) const {
  auto next=std::upper_bound(spans_.begin(),spans_.end(),t,
      [](Rational time,const Span &span) {return time<span.begin;});
  const auto &m=mapping_;
  if (next==spans_.begin()) return {0,std::clamp(m.bias,m.minimum,m.maximum)};
  const auto &span=*std::prev(next);
  const auto elapsed=seconds_between(span.begin,std::min(t,span.end));
  const auto raw=span.from+(span.to-span.from)*elapsed/seconds_between(span.begin,span.end);
  const auto value=m.attack || m.release ? envelope(span,elapsed):
      std::clamp(m.bias+m.gain*raw,m.minimum,m.maximum);
  return {raw,value};
}
}
