#pragma once

// Colours and drawing helpers for the settings window. Everything is drawn by
// hand on a dark surface, so the window does not inherit the grey dialog look.

// Windows 10 APIs (GetDpiForWindow, WM_DPICHANGED, immersive dark mode).
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

namespace theme
{
	struct Rgb
	{
		BYTE r, g, b;

		constexpr COLORREF ref() const { return RGB(r, g, b); }
		Gdiplus::Color color(BYTE alpha = 255) const { return Gdiplus::Color(alpha, r, g, b); }
	};

	inline constexpr Rgb background{ 0x12, 0x14, 0x19 };
	inline constexpr Rgb surface{ 0x17, 0x1A, 0x20 };
	inline constexpr Rgb line{ 0x23, 0x27, 0x2F };
	inline constexpr Rgb field{ 0x0E, 0x10, 0x14 };
	inline constexpr Rgb text{ 0xE9, 0xEB, 0xEF };
	inline constexpr Rgb textMuted{ 0x87, 0x8E, 0x9B };
	inline constexpr Rgb textFaint{ 0x5A, 0x61, 0x6D };
	inline constexpr Rgb accent{ 0xF0, 0xA8, 0x30 };
	inline constexpr Rgb accentDark{ 0x1A, 0x13, 0x04 };
	inline constexpr Rgb accentHover{ 0xFF, 0xBE, 0x4C };
	inline constexpr Rgb live{ 0x4C, 0xC2, 0x6E };
	inline constexpr Rgb idle{ 0x45, 0x4B, 0x56 };
	// Failed actions in the activity box. Muted enough not to shout on a
	// dark ground, distinct enough to pick out at a glance.
	inline constexpr Rgb danger{ 0xE0, 0x5A, 0x4F };

	// Kept for compatibility with older call sites.
	inline constexpr Rgb card = surface;
	inline constexpr Rgb cardEdge = line;

	// Rounded rectangle as a path, so corners come out anti-aliased.
	inline Gdiplus::GraphicsPath* roundedPath(const Gdiplus::RectF& bounds, float radius)
	{
		auto* path = new Gdiplus::GraphicsPath();
		const float diameter = radius * 2.0f;
		if (radius <= 0.0f)
		{
			path->AddRectangle(bounds);
			path->CloseFigure();
			return path;
		}

		path->AddArc(bounds.X, bounds.Y, diameter, diameter, 180.0f, 90.0f);
		path->AddArc(bounds.GetRight() - diameter, bounds.Y, diameter, diameter, 270.0f, 90.0f);
		path->AddArc(bounds.GetRight() - diameter, bounds.GetBottom() - diameter,
			diameter, diameter, 0.0f, 90.0f);
		path->AddArc(bounds.X, bounds.GetBottom() - diameter, diameter, diameter, 90.0f, 90.0f);
		path->CloseFigure();
		return path;
	}

	inline Gdiplus::RectF toRectF(const RECT& r, float inset = 0.0f)
	{
		return Gdiplus::RectF(
			static_cast<float>(r.left) + inset,
			static_cast<float>(r.top) + inset,
			static_cast<float>(r.right - r.left) - inset * 2.0f,
			static_cast<float>(r.bottom - r.top) - inset * 2.0f);
	}

	inline void fillRounded(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds,
		float radius, const Gdiplus::Color& colour)
	{
		Gdiplus::GraphicsPath* path = roundedPath(bounds, radius);
		Gdiplus::SolidBrush brush(colour);
		graphics.FillPath(&brush, path);
		delete path;
	}

	inline void strokeRounded(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds,
		float radius, const Gdiplus::Color& colour, float width = 1.0f)
	{
		// Half-pixel inset keeps a 1px stroke crisp instead of straddling pixels.
		Gdiplus::RectF inset(bounds.X + width / 2.0f, bounds.Y + width / 2.0f,
			bounds.Width - width, bounds.Height - width);
		Gdiplus::GraphicsPath* path = roundedPath(inset, radius);
		Gdiplus::Pen pen(colour, width);
		graphics.DrawPath(&pen, path);
		delete path;
	}
}
