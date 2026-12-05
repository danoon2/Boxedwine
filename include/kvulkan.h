/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#ifndef __KVULKAN_H__
#define __KVULKAN_H__

class XWindow;

class KVulkan {
public:
    virtual ~KVulkan() {}
    // Non-dispatchable Vulkan handles remain 64-bit on 32-bit hosts.
    virtual U64 createVulkanSurface(const std::shared_ptr<XWindow>& wnd, void* instance) = 0;
    virtual void resizeWindow(const std::shared_ptr<XWindow>& wnd) = 0;
    virtual void showWindow(const std::shared_ptr<XWindow>& wnd, bool show) = 0;
    virtual void destroyVulkanSurface(U64 surface) = 0;
    virtual void focusWindow(U32 nativeId) = 0;
    virtual void closeWindow(U32 nativeId) = 0;
    virtual bool warpMouse(S32 x, S32 y) = 0;
};

typedef std::shared_ptr<KVulkan> KVulkanPtr;

#endif
