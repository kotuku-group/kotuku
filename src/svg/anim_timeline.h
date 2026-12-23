#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

enum class RST : char { ALWAYS, WHEN_NOT_ACTIVE, NEVER };
enum class ANIM_EVENT : char { CLICK, MOUSE_DOWN, MOUSE_UP, MOUSE_OVER, MOUSE_OUT, ACCESS_KEY };
enum class ANIM_STATE : char { BEFORE, ACTIVE, AFTER };

// Source timing is kept separately from the state derived for a particular document time.

struct anim_timeline {
   struct syncbase {
      std::string id;
      double offset = 0;
      bool end = false;
      int repeat = 0;
   };

   struct event_ref {
      ANIM_EVENT kind;
      std::string id;
      uint32_t key = 0;
      double offset = 0;
   };

   struct event_instance {
      double trigger_time;
      double instance_time;
   };

   // One start or a regular run of starts. An unbounded run has an infinite last time.
   struct start_run {
      double first;
      double last;
      double step;
      double duration_limit = std::numeric_limits<double>::infinity();
      double end_limit = std::numeric_limits<double>::infinity();

      bool operator==(const start_run &) const = default;

      double limit(double Start) const {
         return std::min(duration_limit, end_limit - Start);
      }

      static double snap_index(double Index) {
         const double nearest = std::round(Index);
         const double tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(1.0, std::abs(Index));
         return std::abs(Index - nearest) <= std::min(tolerance, 0.5) ? nearest : Index;
      }

      double index(double Time) const {
         return snap_index((Time - first) / step);
      }
   };

   std::string id;
   std::vector<double> begin_series;
   std::vector<syncbase> begin_refs;
   std::vector<double> end_series;
   std::vector<syncbase> end_refs;
   std::vector<start_run> ends;
   bool open_end = false;
   std::vector<event_ref> begin_events, end_events;
   std::vector<event_instance> event_begins, event_ends;
   std::vector<start_run> starts;
   double begin_offset = 0;
   double duration = -1; // A missing or indefinite simple duration has no interpolation progress.
   double repeat_count = 0; // Zero means unspecified; negative means indefinite.
   double repeat_duration = 0; // Zero means unspecified; negative means indefinite.
   double min_duration = 0;
   double max_duration = std::numeric_limits<double>::infinity();
   double start_time = 0;
   double end_time = 0;
   double sampled_duration = 0;
   double seek = 0;
   int repeat_index = 0;
   RST restart = RST::ALWAYS;
   ANIM_STATE state = ANIM_STATE::BEFORE;
   bool freeze = false;
   bool no_effect = false; // The timing runs as normal, but no value is applied
   bool cyclic = false;
   bool effect_ended = false;

   double repeating_duration() const {
      const double simple = (duration < 0) ? std::numeric_limits<double>::infinity() : duration;
      double active = simple;
      if (repeat_count < 0) active = simple ? std::numeric_limits<double>::infinity() : 0;
      else if (repeat_count > 0) active = simple * repeat_count;
      else if (repeat_duration != 0) active = simple ? std::numeric_limits<double>::infinity() : 0;
      if (repeat_duration > 0) active = std::min(active, repeat_duration);
      return active;
   }

   // End instances may themselves be a regular series supplied by a syncbase.
   double next_end(double Begin, bool SkipEqual) const {
      double end = std::numeric_limits<double>::infinity();
      for (const auto &run : ends) {
         double time = run.first;
         if ((time < Begin) or (SkipEqual and (time IS Begin))) {
            if (not run.step) continue;
            const double index = run.index(Begin);
            time += (SkipEqual ? std::floor(index) + 1 : std::ceil(index)) * run.step;
         }
         if (time <= run.last) end = std::min(end, time);
      }
      return end;
   }

   double active_duration(double Limit = std::numeric_limits<double>::infinity()) const {
      // A minimum extends the interval used for restart and syncbase timing, without extending the effect.
      double active = std::min(repeating_duration(), Limit);
      if (min_duration <= max_duration) active = std::clamp(active, min_duration, max_duration);
      return active;
   }

   double interval_end(size_t Run) const {
      const auto &run = starts[Run];
      if (not std::isfinite(run.last)) return run.last;
      const double end = run.last + active_duration(run.limit(run.last));
      return Run + 1 < starts.size() ? std::min(end, starts[Run+1].first) : end;
   }

   void evaluate(double Time) {
      start_time = end_time = seek = 0;
      repeat_index = 0;
      state = ANIM_STATE::BEFORE;
      effect_ended = false;
      const auto next = std::ranges::upper_bound(starts, Time, {}, &start_run::first);
      if (next IS starts.begin()) return;
      const auto &run = *std::prev(next);
      start_time = std::min(Time, run.last);
      if (run.step > 0 and start_time < run.last) {
         const double offset = Time - run.first;
         const double phase = std::fmod(offset, run.step);
         const double tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(offset, run.step);
         start_time = run.step - phase <= std::min(tolerance, run.step * 0.5) ? Time : Time - phase;
      }
      else if (not run.step) start_time = run.first;
      double elapsed = Time - start_time;
      const double active = active_duration(run.limit(start_time));
      const double tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(std::abs(elapsed), active);
      if (std::isfinite(active) and (std::abs(elapsed - active) <= tolerance)) {
         elapsed = active;
      }
      const double effect = sampled_duration = std::min(repeating_duration(), active);
      const double effect_tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(std::abs(elapsed), effect);
      if (std::isfinite(effect) and (std::abs(elapsed - effect) <= effect_tolerance)) elapsed = effect;
      state = (elapsed < active) ? ANIM_STATE::ACTIVE : ANIM_STATE::AFTER;
      effect_ended = elapsed >= effect;
      if (state IS ANIM_STATE::AFTER) end_time = start_time + active;
      if (duration < 0) return;
      if (!duration) { seek = 1; return; }

      const double sample = std::min(elapsed, effect);
      double cycles = sample / duration;
      if (!std::isfinite(cycles)) {
         seek = std::fmod(sample, duration) / duration;
         repeat_index = std::numeric_limits<int>::max();
         return;
      }
      const double nearest = std::round(cycles);
      if (std::abs(cycles - nearest) <= 8 * std::numeric_limits<double>::epsilon() * std::max(1.0, cycles)) {
         cycles = nearest;
      }
      double index = std::floor(cycles);
      seek = cycles - index;
      if (effect_ended and (sample > 0) and (seek IS 0)) {
         seek = 1;
         index--;
      }
      repeat_index = int(std::clamp(index, 0.0, double(std::numeric_limits<int>::max())));
   }

   bool contributes() const {
      return (not no_effect) and (state != ANIM_STATE::BEFORE) and (!effect_ended or freeze);
   }

   void record_event(double Time, double Offset = 0, bool Begin = true) {
      if (std::isfinite(Time + Offset)) {
         (Begin ? event_begins : event_ends).push_back({ Time, Time + Offset });
      }
   }

   bool discard_events_after(double Time) {
      const auto future = [Time](const event_instance &Instance) { return Instance.trigger_time > Time; };
      const auto begins = std::erase_if(event_begins, future);
      const auto ends = std::erase_if(event_ends, future);
      return begins or ends;
   }
};

// Append candidates in time order. For whenNotActive, skip the occupied part of the run and
// retain only every Nth candidate, where N is the number of steps needed for an interval to end.

inline bool append_animation_starts(anim_timeline &Anim, anim_timeline::start_run Run,
   bool FixedStep = false)
{
   auto &starts = Anim.starts;
   if ((Anim.restart IS RST::NEVER) and not starts.empty()) return false;
   if (Run.first > Run.last or not std::isfinite(Run.first)) return false;
   if (not starts.empty()) {
      const double last = starts.back().last;
      const double available = Anim.restart IS RST::WHEN_NOT_ACTIVE ? Anim.interval_end(starts.size()-1) : last;
      if ((Run.first <= last) or (Run.first < available)) {
         if (not Run.step or not std::isfinite(available)) return false;
         const double skip = std::max(std::ceil(Run.index(available)), std::floor(Run.index(last)) + 1);
         Run.first += skip * Run.step;
         if (Run.first > Run.last or not std::isfinite(Run.first)) return false;
      }
   }
   const bool shared_end = not starts.empty() and (Anim.interval_end(starts.size()-1) IS Run.first);
   Run.end_limit = Anim.next_end(Run.first, shared_end);
   if (not std::isfinite(Run.end_limit) and not Anim.ends.empty() and not Anim.open_end) return false;
   // Matching recurring clocks have the same cut-off relative to every start. Keep the whole run compact.
   if (FixedStep and Run.step and std::isfinite(Run.end_limit)) {
      for (const auto &end : Anim.ends) {
         if (not end.step or Run.first < end.first or Run.end_limit > end.last) continue;
         const double stride = anim_timeline::start_run::snap_index(Run.step / end.step);
         const double delay = Run.end_limit - Run.first;
         if (stride < 1 or stride != std::floor(stride) or delay <= 0 or delay > end.step) continue;
         // At a shared boundary, each interval must reach the next start for the equal end to be skipped again.
         if ((delay IS end.step) and ((Run.step != delay) or (Anim.active_duration(delay) != delay))) continue;
         const bool competing = std::ranges::any_of(Anim.ends, [&](const auto &Other) {
            return (&Other != &end) and (Other.last >= Run.first) and (Other.first <= end.last);
         });
         if (competing) continue;
         Run.duration_limit = delay;
         Run.end_limit = std::numeric_limits<double>::infinity();
         Run.last = std::min(Run.last, end.last - delay);
         break;
      }
   }
   if (Run.step and std::isfinite(Run.end_limit)) {
      // Keep starts before the boundary together. A start on the boundary can use the following end.
      const double count = std::max(1.0, std::ceil(Run.index(Run.end_limit)));
      Run.last = std::min(Run.last, Run.first + (count - 1) * Run.step);
   }
   const double active = Anim.active_duration(Run.duration_limit);
   if (Anim.restart IS RST::NEVER) Run.step = 0;
   else if ((Anim.restart IS RST::WHEN_NOT_ACTIVE) and (Run.step > 0) and (active > Run.step)) {
      const double stride = std::ceil(anim_timeline::start_run::snap_index(active / Run.step));
      Run.step *= stride;
      if (not std::isfinite(Run.step)) Run.step = 0;
   }
   if (not Run.step) Run.last = Run.first;
   else if (std::isfinite(Run.last)) Run.last = Run.first + std::floor(Run.index(Run.last)) * Run.step;
   starts.push_back(Run);
   return true;
}

inline void append_syncbase_candidates(anim_timeline &Anim, anim_timeline::start_run Run)
{
   while (append_animation_starts(Anim, Run, true)) {
      const double last = Anim.starts.back().last;
      if (not Run.step or last >= Run.last or not std::isfinite(last)) break;
      const double next = Run.first + (std::floor(Run.index(last)) + 1) * Run.step;
      if (next <= last) break;
      Run.first = next;
   }
}

inline void resolve_self_starts(anim_timeline &Anim, const std::vector<double> &Begins, double Offset)
{
   const double step = Anim.active_duration() + Offset;
   double next = Begins.front();
   for (size_t i=0; i < Begins.size(); i++) {
      if (append_animation_starts(Anim, { Begins[i], Begins[i], 0 })) {
         next = Anim.interval_end(Anim.starts.size()-1) + Offset;
      }
      const double limit = i+1 < Begins.size() ? Begins[i+1] : std::numeric_limits<double>::infinity();
      while (std::isfinite(next) and next < limit and not Anim.starts.empty() and next > Anim.starts.back().last) {
         anim_timeline::start_run run { next, next, 0 };
         if (std::isfinite(step) and step > 0) {
            run.step = step;
            run.last = std::isfinite(limit) ? next + (std::ceil(run.index(limit)) - 1) * step : limit;
         }
         if (not append_animation_starts(Anim, run)) break;
         next = Anim.interval_end(Anim.starts.size()-1) + Offset;
      }
   }
}

// An end-relative reference follows the regular ends within each run and the final end separately.
// A later start can interrupt that final interval, giving it a different offset from the regular ends.

inline void append_syncbase_runs(const anim_timeline &Source, const anim_timeline::syncbase &Ref,
   std::vector<anim_timeline::start_run> &Runs)
{
   for (size_t i = 0; i < Source.starts.size(); i++) {
      auto run = Source.starts[i];
      if (Ref.repeat) {
         const double elapsed = Ref.repeat * Source.duration;
         if (elapsed <= 0 or elapsed >= Source.repeating_duration()) continue;
         const double offset = elapsed + Ref.offset;
         if (run.step > elapsed and Source.active_duration(run.duration_limit) > elapsed) {
            const double last = run.last - run.step;
            if (last >= run.first) Runs.push_back({ run.first + offset, last + offset, run.step });
         }
         if (run.last + elapsed < Source.interval_end(i)) {
            Runs.push_back({ run.last + offset, run.last + offset, 0 });
         }
      }
      else if (Ref.end) {
         const double end = Source.interval_end(i) + Ref.offset;
         if (run.step > 0) {
            const double regular_end = std::min(Source.active_duration(run.duration_limit), run.step);
            const double last = run.last - run.step;
            if (last >= run.first) Runs.push_back({ run.first + regular_end + Ref.offset,
               last + regular_end + Ref.offset, run.step });
         }
         if (std::isfinite(end)) Runs.push_back({ end, end, 0 });
      }
      else Runs.push_back({ run.first + Ref.offset, run.last + Ref.offset, run.step });
   }
}

inline void resolve_syncbase_starts(anim_timeline &Anim, const std::vector<double> &Begins,
   const std::vector<anim_timeline::start_run> &Runs)
{
   auto begin = Begins.begin();
   for (auto run : Runs) {
      while ((begin != Begins.end()) and (*begin <= run.last)) {
         if ((run.step > 0) and (*begin > run.first)) {
            const double split = std::ceil(run.index(*begin));
            append_syncbase_candidates(Anim, { run.first, run.first + (split - 1) * run.step, run.step });
            run.first += split * run.step;
         }
         append_syncbase_candidates(Anim, { *begin, *begin, 0 });
         ++begin;
      }
      append_syncbase_candidates(Anim, run);
   }
   for (; begin != Begins.end(); ++begin) append_syncbase_candidates(Anim, { *begin, *begin, 0 });
}

// Resolve dependencies before their consumers. The explicit DFS stack bounds native stack use for long chains.
// A component with an end reference can settle once its independently resolvable starts have been published.

inline double resolve_animation_times(const std::vector<anim_timeline *> &Animations, double Time)
{
   struct visit {
      size_t order = 0;
      size_t low = 0;
      size_t component = 0;
      bool self_cycle = false;
   };
   struct frame { anim_timeline *anim; size_t ref = 0; };
   std::unordered_map<std::string, anim_timeline *> ids;
   std::unordered_map<anim_timeline *, visit> visits;
   std::vector<anim_timeline *> pending, component;
   std::vector<frame> stack;
   size_t order = 0;

   // Resolve irregular recurring intersections through the sampling window, including future instances that a
   // negative syncbase offset could bring back into the window.
   const double window = Time + std::max(1.0, std::abs(Time));
   double horizon = window;
   for (auto anim : Animations) {
      anim->starts.clear();
      anim->ends.clear();
      anim->cyclic = false;
      if (not anim->id.empty()) ids.emplace(anim->id, anim);
      for (const auto &ref : anim->begin_refs) horizon -= std::min(0.0, ref.offset);
      for (const auto &ref : anim->end_refs) horizon -= std::min(0.0, ref.offset);
   }
   double resolved_until = std::numeric_limits<double>::infinity();

   const auto resolve = [&](anim_timeline &Anim) {
      std::vector<double> begins;
      std::vector<anim_timeline::start_run> runs;
      if (Anim.begin_series.empty()) begins.push_back(Anim.begin_offset);
      else begins = Anim.begin_series;
      for (const auto &begin : Anim.event_begins) begins.push_back(begin.instance_time);
      Anim.ends.clear();
      for (double end : Anim.end_series) Anim.ends.push_back({ end, end, 0 });
      for (const auto &end : Anim.event_ends) Anim.ends.push_back({ end.instance_time, end.instance_time, 0 });
      for (const auto &ref : Anim.end_refs) {
         if (auto source = ids.find(ref.id); source != ids.end()) {
            append_syncbase_runs(*source->second, ref, Anim.ends);
         }
      }
      double self_offset = -1;
      for (const auto &ref : Anim.begin_refs) {
         const auto source = ids.find(ref.id);
         if (source IS ids.end()) continue;
         auto dependency = source->second;
         if (dependency IS &Anim) {
            if (ref.end and ref.offset >= 0 and (Anim.begin_refs.size() IS 1)) self_offset = ref.offset;
            continue;
         }
         if (Anim.begin_refs.size() IS 1) append_syncbase_runs(*dependency, ref, runs);
         else if (ref.repeat) {
            std::vector<anim_timeline::start_run> repeats;
            append_syncbase_runs(*dependency, ref, repeats);
            for (const auto &run : repeats) {
               begins.push_back(run.first);
               if (not run.step) continue;
               if (run.last > horizon) resolved_until = window;
               const double last = std::min(run.last, horizon);
               for (double i = 1; run.first + i * run.step <= last; i++) {
                  begins.push_back(run.first + i * run.step);
               }
            }
         }
         else {
            for (size_t i = 0; i < dependency->starts.size(); i++) {
               const auto &run = dependency->starts[i];
               const double instance = ref.end ? std::min(dependency->interval_end(i),
                  run.first + dependency->active_duration(run.limit(run.first))) : run.first;
               begins.push_back(instance + ref.offset);
            }
         }
      }
      if (self_offset >= 0 or std::ranges::any_of(runs, [](const auto &Run) {
         return not std::isfinite(Run.last);
      })) {
         for (auto &end : Anim.ends) {
            if (std::isfinite(end.last)) continue;
            end.last = end.first + std::max(0.0, std::ceil(end.index(horizon)) + 1) * end.step;
            resolved_until = window;
         }
      }
      std::erase_if(begins, [](double Time) { return not std::isfinite(Time); });
      std::sort(begins.begin(), begins.end());
      begins.erase(std::unique(begins.begin(), begins.end()), begins.end());

      auto previous = std::move(Anim.starts);
      Anim.starts.clear();
      if (self_offset >= 0 and not begins.empty() and (Anim.restart != RST::NEVER)) {
         resolve_self_starts(Anim, begins, self_offset);
      }
      else resolve_syncbase_starts(Anim, begins, runs);
      return Anim.starts != previous;
   };

   const auto push = [&](anim_timeline *Anim) {
      auto &entry = visits[Anim];
      entry.order = entry.low = ++order;
      pending.push_back(Anim);
      stack.push_back({ Anim });
   };

   for (auto root : Animations) {
      if (visits[root].order) continue;
      push(root);
      while (not stack.empty()) {
         auto &frame = stack.back();
         auto anim = frame.anim;
         auto &entry = visits[anim];
         if (frame.ref < anim->begin_refs.size() + anim->end_refs.size()) {
            const auto index = frame.ref++;
            const bool begin = index < anim->begin_refs.size();
            const auto &ref = begin ? anim->begin_refs[index] : anim->end_refs[index - anim->begin_refs.size()];
            const auto found = ids.find(ref.id);
            if (found IS ids.end()) continue;
            auto source = found->second;
            if (source IS anim) {
               if (begin and ref.end and ref.offset >= 0 and (anim->begin_refs.size() IS 1)) continue;
               entry.self_cycle = true;
            }
            const auto &dependency = visits[source];
            if (not dependency.order) push(source);
            else if (not dependency.component) entry.low = std::min(entry.low, dependency.order);
            continue;
         }

         if (entry.low IS entry.order) {
            component.clear();
            do {
               auto member = pending.back();
               pending.pop_back();
               visits[member].component = entry.order;
               component.push_back(member);
            } while (component.back() != anim);

            if ((component.size() IS 1) and not entry.self_cycle) resolve(*anim);
            else {
               const bool has_end_dependency = std::ranges::any_of(component, [&](const auto *Member) {
                  return std::ranges::any_of(Member->end_refs, [&](const auto &Ref) {
                     auto source = ids.find(Ref.id);
                     return (source != ids.end()) and (visits[source->second].component IS entry.order);
                  });
               });

               // A pass can propagate a change across the component. Allow a pass per member and check that
               // the resulting intervals are stable before exposing them to downstream animations.
               bool stable = false;
               if (has_end_dependency) {
                  for (size_t pass = 0; pass <= component.size(); pass++) {
                     bool changed = false;
                     for (auto member : component) changed |= resolve(*member);
                     if (not changed) {
                        stable = true;
                        break;
                     }
                  }
               }
               if (not stable) {
                  for (auto member : component) {
                     member->starts.clear();
                     member->ends.clear();
                     member->cyclic = true;
                  }
               }
            }
         }

         stack.pop_back();
         if (not stack.empty()) {
            auto &parent = visits[stack.back().anim];
            parent.low = std::min(parent.low, entry.low);
         }
      }
   }
   return resolved_until;
}
