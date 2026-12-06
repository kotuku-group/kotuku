#pragma once

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

enum class RST : char { ALWAYS, WHEN_NOT_ACTIVE, NEVER };
enum class ANIM_STATE : char { BEFORE, ACTIVE, AFTER };

// Source timing is kept separately from the state derived for a particular document time.

struct anim_timeline {
   struct syncbase {
      std::string id;
      double offset = 0;
      bool end = false;
   };

   // One start or a regular run of starts. An unbounded run has an infinite last time.
   struct start_run {
      double first;
      double last;
      double step;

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
   std::vector<double> event_times;
   std::vector<start_run> starts;
   double begin_offset = 0;
   double duration = -1; // A missing or indefinite simple duration has no interpolation progress.
   double repeat_count = 0; // Zero means unspecified; negative means indefinite.
   double repeat_duration = 0; // Zero means unspecified; negative means indefinite.
   double min_duration = 0;
   double max_duration = std::numeric_limits<double>::infinity();
   double start_time = 0;
   double end_time = 0;
   double seek = 0;
   int repeat_index = 0;
   RST restart = RST::ALWAYS;
   ANIM_STATE state = ANIM_STATE::BEFORE;
   bool freeze = false;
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

   double active_duration() const {
      // A minimum extends the interval used for restart and syncbase timing, without extending the effect.
      double active = repeating_duration();
      if (min_duration <= max_duration) active = std::clamp(active, min_duration, max_duration);
      return active;
   }

   double effect_duration() const {
      return std::min(repeating_duration(), active_duration());
   }

   double interval_end(size_t Run) const {
      const double end = starts[Run].last + active_duration();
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
      const double active = active_duration();
      const double tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(std::abs(elapsed), active);
      if (std::isfinite(active) and (std::abs(elapsed - active) <= tolerance)) {
         elapsed = active;
      }
      const double effect = effect_duration();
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
      return (state != ANIM_STATE::BEFORE) and (!effect_ended or freeze);
   }

   void record_event(double Time) {
      if (std::isfinite(Time)) event_times.push_back(Time);
   }

   bool discard_events_after(double Time) {
      const auto size = event_times.size();
      std::erase_if(event_times, [Time](double Instance) { return Instance > Time; });
      return size != event_times.size();
   }
};

// Append candidates in time order. For whenNotActive, skip the occupied part of the run and
// retain only every Nth candidate, where N is the number of steps needed for an interval to end.

inline bool append_animation_starts(anim_timeline &Anim, anim_timeline::start_run Run)
{
   auto &starts = Anim.starts;
   if ((Anim.restart IS RST::NEVER) and not starts.empty()) return false;
   if (Run.first > Run.last or not std::isfinite(Run.first)) return false;
   const double active = Anim.active_duration();
   if (not starts.empty()) {
      const double last = starts.back().last;
      const double available = last + (Anim.restart IS RST::WHEN_NOT_ACTIVE ? active : 0);
      if ((Run.first <= last) or (Run.first < available)) {
         if (not Run.step or not std::isfinite(available)) return false;
         const double skip = std::max(std::ceil(Run.index(available)), std::floor(Run.index(last)) + 1);
         Run.first += skip * Run.step;
         if (Run.first > Run.last or not std::isfinite(Run.first)) return false;
      }
   }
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

inline void resolve_self_starts(anim_timeline &Anim, const std::vector<double> &Begins, double Step)
{
   anim_timeline::start_run run { Begins.front(), 0, Step };
   for (double begin : Begins) {
      if (run.first < begin) {
         run.last = run.first + (std::ceil(run.index(begin)) - 1) * Step;
         if (append_animation_starts(Anim, run)) run.first = Anim.starts.back().last + Step;
      }
      if (append_animation_starts(Anim, { begin, begin, 0 })) run.first = begin + Step;
   }
   run.last = std::numeric_limits<double>::infinity();
   append_animation_starts(Anim, run);
}

// An end-relative reference follows the regular ends within each run and the final end separately.
// A later start can interrupt that final interval, giving it a different offset from the regular ends.

inline void append_syncbase_runs(const anim_timeline &Source, const anim_timeline::syncbase &Ref,
   std::vector<anim_timeline::start_run> &Runs)
{
   for (size_t i = 0; i < Source.starts.size(); i++) {
      auto run = Source.starts[i];
      if (Ref.end) {
         const double end = Source.interval_end(i) + Ref.offset;
         if (run.step > 0) {
            const double regular_end = std::min(Source.active_duration(), run.step);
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
            append_animation_starts(Anim, { run.first, run.first + (split - 1) * run.step, run.step });
            run.first += split * run.step;
         }
         append_animation_starts(Anim, { *begin, *begin, 0 });
         ++begin;
      }
      append_animation_starts(Anim, run);
   }
   for (; begin != Begins.end(); ++begin) append_animation_starts(Anim, { *begin, *begin, 0 });
}

// Resolve dependencies before their consumers.  The explicit DFS stack also bounds native stack use for long chains.
// Resolve end-relative self restarts from their independent start. Other cycles remain unresolved.

inline void resolve_animation_times(const std::vector<anim_timeline *> &Animations)
{
   std::unordered_map<std::string, anim_timeline *> ids;
   std::unordered_map<anim_timeline *, unsigned char> visits;
   for (auto anim : Animations) {
      anim->starts.clear();
      anim->cyclic = false;
      if (!anim->id.empty()) ids.emplace(anim->id, anim);
   }

   struct frame { anim_timeline *anim; size_t ref = 0; };
   std::vector<frame> stack;
   for (auto root : Animations) {
      if (visits[root]) continue;
      visits[root] = 1;
      stack.push_back({ root });
      while (!stack.empty()) {
         auto &entry = stack.back();
         auto anim = entry.anim;
         if (entry.ref < anim->begin_refs.size()) {
            const auto &ref = anim->begin_refs[entry.ref++];
            const auto found = ids.find(ref.id);
            if (found IS ids.end()) continue;
            auto source = found->second;
            if ((source IS anim) and ref.end and (ref.offset >= 0) and (anim->begin_refs.size() IS 1)) {
               continue;
            }
            if (!visits[source]) {
               visits[source] = 1;
               stack.push_back({ source });
            }
            else if (visits[source] IS 1) {
               bool member = false;
               for (auto &item : stack) {
                  if (item.anim IS source) member = true;
                  if (member) item.anim->cyclic = true;
               }
            }
            continue;
         }

         if (!anim->cyclic) {
            std::vector<double> begins;
            std::vector<anim_timeline::start_run> runs;
            if (anim->begin_series.empty()) begins.push_back(anim->begin_offset);
            else begins = anim->begin_series;
            begins.insert(begins.end(), anim->event_times.begin(), anim->event_times.end());
            const double active = anim->active_duration();
            double self_period = 0;
            for (auto &ref : anim->begin_refs) {
               const auto source = ids.find(ref.id);
               if (source IS ids.end()) continue;
               auto dependency = source->second;
               if (dependency IS anim) {
                  self_period = active + ref.offset;
                  continue;
               }
               if (anim->begin_refs.size() IS 1) append_syncbase_runs(*dependency, ref, runs);
               else {
                  for (size_t i = 0; i < dependency->starts.size(); i++) {
                     const auto &run = dependency->starts[i];
                     const double instance = ref.end ? std::min(dependency->interval_end(i),
                        run.first + dependency->active_duration()) : run.first;
                     begins.push_back(instance + ref.offset);
                  }
               }
            }
            std::erase_if(begins, [](double Time) { return !std::isfinite(Time); });
            std::sort(begins.begin(), begins.end());
            begins.erase(std::unique(begins.begin(), begins.end()), begins.end());

            if (std::isfinite(self_period) and (self_period > 0) and (not begins.empty()) and
                (anim->restart != RST::NEVER)) {
               resolve_self_starts(*anim, begins, self_period);
            }
            else resolve_syncbase_starts(*anim, begins, runs);
         }
         visits[anim] = 2;
         stack.pop_back();
      }
   }
}
