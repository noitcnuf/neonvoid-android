// FILE: core/math_types.h
#pragma once
#include <cmath>

// Trigonometric constants
constexpr float PI = 3.1415926535f;
constexpr float DEG2RAD = PI / 180.0f;

// 2D Vector operations
struct Vec2 {
    float x, y;

    Vec2 operator+(const Vec2& o) const { return {x + o.x, y + o.y}; }
    Vec2 operator-(const Vec2& o) const { return {x - o.x, y - o.y}; }
    Vec2 operator*(float s) const { return {x * s, y * s}; }
    float dot(const Vec2& o) const { return x * o.x + y * o.y; }
    float magSq() const { return x*x + y*y; }
    Vec2 norm() const { float m = std::sqrt(magSq()); return (m > 0) ? Vec2{x/m, y/m} : Vec2{0,0}; }
    Vec2 perp() const { return {-y, x}; }
};

// RGBA color model (values in range [0.0, 1.0])
struct Color { float r, g, b, a; };

