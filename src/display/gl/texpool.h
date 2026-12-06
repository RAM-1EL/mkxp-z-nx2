/*
** texpool.h
**
** This file is part of mkxp.
**
** Copyright (C) 2013 - 2021 Amaryllis Kulla <ancurio@mapleshrine.eu>
**
** mkxp is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 2 of the License, or
** (at your option) any later version.
**
** mkxp is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with mkxp.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef TEXPOOL_H
#define TEXPOOL_H

#include "gl-util.h"
#include "exception.h"

struct TexPoolPrivate;

class TexPool
{
public:
#ifdef __SWITCH__
	/* Creating a texture and its FBO costs ~4 ms through zink: keep more
	 * of them (Essentials rebuilds ~100 small window bitmaps per menu). */
	TexPool(uint32_t maxMemSize = 256u << 20);
#else
	TexPool(uint32_t maxMemSize = 20000000 /* 20 MB */);
#endif
	~TexPool();

	TEXFBO request(Exception &exception, int width, int height);
	void release(TEXFBO &obj);

	void disable();

	void clear();

private:
	TexPoolPrivate *p;
};

#ifdef __SWITCH__
/* Pool hits, misses, microseconds spent creating textures on a miss,
 * microseconds spent clearing new bitmaps (NX2.texpool_stats). */
struct NxPoolStats { unsigned long long hits, misses, missUs, clearUs; };
extern NxPoolStats nxPoolStats;
unsigned long long nxNowUs();
#endif

#endif // TEXPOOL_H
