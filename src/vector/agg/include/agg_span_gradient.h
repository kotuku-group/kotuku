// Anti-Grain Geometry - Version 2.4
// Copyright (C) 2002-2005 Maxim Shemanarev (http://www.antigrain.com)
//
// Permission to copy, use, modify, sell and distribute this software
// is granted provided this copyright notice appears in all copies.
// This software is provided "as is" without express or implied
// warranty, and with no claim as to its suitability for any purpose.
// ---
// Generates colour spans by sampling gradient functions and colour lookup tables. Hooks into span interpolators,
// gradient_lut, and renderer_scanline. In the vector renderer it paints linear, radial, contour, and custom gradients
// into rasterised coverage spans.

#pragma once

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <cstdint>
#include "agg_basics.h"
#include "agg_math.h"
#include "agg_array.h"

namespace agg {

const int gradient_subpixel_shift = 4;
const int gradient_subpixel_scale = 1 << gradient_subpixel_shift;
const int gradient_subpixel_mask  = gradient_subpixel_scale - 1;
const int out_of_bounds = std::numeric_limits<int>::min();

template<class ColorT, class Interpolator, class GradientF,  class ColorF>
class span_gradient {
public:
    typedef Interpolator interpolator_type;
    typedef ColorT color_type;

    const int downscale_shift = interpolator_type::subpixel_shift - gradient_subpixel_shift;
    static const int reciprocal_shift = 24;

    span_gradient() {}

    span_gradient(interpolator_type& inter, const GradientF& gradient_function,
                    const ColorF& color_function, double d1, double d2, std::optional<ColorT> fallback = std::nullopt) :
        m_interpolator(&inter),
        m_gradient_function(&gradient_function),
        m_color_function(&color_function),
        m_d1(iround(d1 * gradient_subpixel_scale)),
        m_d2(iround(d2 * gradient_subpixel_scale))
    {
        if (fallback.has_value()) m_fallback = fallback.value();
        else m_fallback.clear();
    }

    interpolator_type& interpolator() { return *m_interpolator; }
    const GradientF& gradient_function() const { return *m_gradient_function; }
    const ColorF& color_function() const { return *m_color_function; }
    double d1() const { return double(m_d1) / gradient_subpixel_scale; }
    double d2() const { return double(m_d2) / gradient_subpixel_scale; }

    void interpolator(interpolator_type& i) { m_interpolator = &i; }
    void gradient_function(const GradientF& gf) { m_gradient_function = &gf; }
    void color_function(const ColorF& cf) { m_color_function = &cf; }
    void d1(double v) { m_d1 = iround(v * gradient_subpixel_scale); }
    void d2(double v) { m_d2 = iround(v * gradient_subpixel_scale); }
    void fallback(ColorT col) { m_fallback = col; }

    void before_start(color_type Colour) { m_before_start = Colour; }

    void prepare() {}

    void generate(color_type* span, int x, int y, unsigned len) {
        int dd = m_d2 - m_d1;
        if (dd < 1) dd = 1;
        // The fixed-point reciprocal hoists an integer division out of the per-pixel loop.
        const int colour_count = int(m_color_function->size());
        const auto below = m_before_start.value_or((*m_color_function)[0]);
        const int64_t scale = (int64_t(colour_count) << reciprocal_shift) / dd;
        m_interpolator->begin(x+0.5, y+0.5, len);
        do {
            m_interpolator->coordinates(&x, &y);
            int d = m_gradient_function->calculate(x >> downscale_shift, y >> downscale_shift, m_d2);
            if (d IS out_of_bounds) {
                *span++ = m_fallback;
            }
            else if (d < m_d1) {
                *span++ = below;
            }
            else {
                const int64_t index = ((int64_t(d) - m_d1) * scale) >> reciprocal_shift;
                *span++ = (*m_color_function)[unsigned(std::min<int64_t>(index, colour_count - 1))];
            }
            ++(*m_interpolator);
        }
        while(--len);
    }

private:
    interpolator_type* m_interpolator;
    const GradientF*   m_gradient_function;
    const ColorF*      m_color_function;
    int                m_d1;
    int                m_d2;
    color_type         m_fallback;
    std::optional<color_type> m_before_start;
};

template<class ColorT> struct gradient_linear_color {
    typedef ColorT color_type;

    gradient_linear_color() {}
    gradient_linear_color(const color_type& c1, const color_type& c2, unsigned size = 256) :
        m_c1(c1), m_c2(c2), m_size(size) {}

    unsigned size() const { return m_size; }
    color_type operator [] (unsigned v) const {
        return m_c1.gradient(m_c2, double(v) / double(m_size - 1));
    }

    void colors(const color_type& c1, const color_type& c2, unsigned size = 256) {
        m_c1 = c1;
        m_c2 = c2;
        m_size = size;
    }

    color_type m_c1;
    color_type m_c2;
    unsigned m_size;
};

class gradient_radial {
public:
    static inline int calculate(int x, int y, int) {
        return int(std::sqrt(x*x + y*y));
    }
};

class gradient_radial_d {
public:
    static inline int calculate(int x, int y, int) {
        return uround(sqrt(double(x)*double(x) + double(y)*double(y)));
    }
};

class gradient_radial_focus {
public:
    gradient_radial_focus() : m_r(100 * gradient_subpixel_scale), m_fx(0), m_fy(0) {
        update_values();
    }

    gradient_radial_focus(double r, double fx, double fy) :
        m_r (iround(r  * gradient_subpixel_scale)),
        m_fx(iround(fx * gradient_subpixel_scale)),
        m_fy(iround(fy * gradient_subpixel_scale))
    {
        update_values();
    }

    void init(double r, double fx, double fy) {
        m_r  = iround(r  * gradient_subpixel_scale);
        m_fx = iround(fx * gradient_subpixel_scale);
        m_fy = iround(fy * gradient_subpixel_scale);
        update_values();
    }

    double radius()  const { return double(m_r)  / gradient_subpixel_scale; }
    double focus_x() const { return double(m_fx) / gradient_subpixel_scale; }
    double focus_y() const { return double(m_fy) / gradient_subpixel_scale; }

    int calculate(int x, int y, int) const {
        double dx = x - m_fx;
        double dy = y - m_fy;
        double d2 = dx * m_fy - dy * m_fx;
        double d3 = m_r2 * (dx * dx + dy * dy) - d2 * d2;
        return iround((dx * m_fx + dy * m_fy + sqrt(fabs(d3))) * m_mul);
    }

private:
    void update_values() {
        // Calculate the invariant values. In case the focal center lies exactly on the gradient circle the divisor degenerates
        // into zero. In this case we just move the focal center by one subpixel unit possibly in the direction to the origin (0,0)
        // and calculate the values again.

        m_r2  = double(m_r)  * double(m_r);
        m_fx2 = double(m_fx) * double(m_fx);
        m_fy2 = double(m_fy) * double(m_fy);
        double d = (m_r2 - (m_fx2 + m_fy2));
        if (d == 0) {
            if (m_fx) { if (m_fx < 0) ++m_fx; else --m_fx; }
            if (m_fy) { if (m_fy < 0) ++m_fy; else --m_fy; }
            m_fx2 = double(m_fx) * double(m_fx);
            m_fy2 = double(m_fy) * double(m_fy);
            d = (m_r2 - (m_fx2 + m_fy2));
        }
        m_mul = m_r / d;
    }

    int    m_r;
    int    m_fx;
    int    m_fy;
    double m_r2;
    double m_fx2;
    double m_fy2;
    double m_mul;
};

class gradient_x {
public:
    static int calculate(int x, int, int) { return x; }
};

class gradient_y {
public:
    static int calculate(int, int y, int) { return y; }
};

class gradient_diamond {
public:
    static inline int calculate(int x, int y, int) {
        int ax = abs(x);
        int ay = abs(y);
        return ax > ay ? ax : ay;
    }
};

class gradient_xy {
public:
    static inline int calculate(int x, int y, int d) {
        return abs(x) * abs(y) / d;
    }
};

class gradient_sqrt_xy {
public:
    static inline int calculate(int x, int y, int) {
        return std::sqrt(abs(x) * abs(y));
    }
};

class gradient_conic {
public:
    static inline int calculate(int x, int y, int d) {
        return uround(fabs(atan2(double(y), double(x))) * double(d) / pi);
    }
};

class gradient_conic_span {
public:
    explicit gradient_conic_span(double span) :
        m_span(span)
    {
        if (m_span <= 0.0) m_span = 1.0;
        else if (m_span > 1.0) m_span = 1.0;
    }

    inline int calculate(int x, int y, int d) const {
        double angle = atan2(double(y), double(x));
        if (angle < 0.0) angle += pi * 2.0;
        return uround(angle * double(d) / (pi * 2.0 * m_span));
    }

private:
    double m_span;
};

class gradient_conic_reflect_span {
public:
    explicit gradient_conic_reflect_span(double span) :
        m_span(span)
    {
        if (m_span <= 0.0) m_span = 1.0;
        else if (m_span > 1.0) m_span = 1.0;
    }

    inline int calculate(int x, int y, int d) const {
        double angle = atan2(double(y), double(x));
        if (angle < 0.0) angle += pi * 2.0;
        return uround(angle * double(d) / (pi * m_span));
    }

private:
    double m_span;
};

template<class GradientF> class gradient_clip_adaptor {
public:
    gradient_clip_adaptor(const GradientF& gradient) : m_gradient(&gradient) {}

    inline int calculate(int x, int y, int d) const {
        int ret = m_gradient->calculate(x, y, d);
        if ((ret < 0) or (ret >= d)) return out_of_bounds;
        return ret;
    }

private:
    const GradientF* m_gradient;
};

template<class GradientF> class gradient_repeat_adaptor {
public:
    gradient_repeat_adaptor(const GradientF& gradient) : m_gradient(&gradient) {}

    inline int calculate(int x, int y, int d) const {
        int ret = m_gradient->calculate(x, y, d) % d;
        if (ret < 0) ret += d;
        return ret;
    }

private:
    const GradientF* m_gradient;
};

template<class GradientF> class gradient_reflect_adaptor {
public:
    gradient_reflect_adaptor(const GradientF& gradient) : m_gradient(&gradient) {}

    inline int calculate(int x, int y, int d) const {
        int d2 = d << 1;
        int ret = m_gradient->calculate(x, y, d) % d2;
        if(ret <  0) ret += d2;
        if(ret >= d) ret  = d2 - ret;
        return ret;
    }

private:
    const GradientF* m_gradient;
};

} // namespace
