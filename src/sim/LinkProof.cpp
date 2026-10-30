// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/LinkProof.hpp"

// Jolt's headers need the configuration from Jolt.h but don't include it, so it comes first.
#include <Jolt/Jolt.h>
// This comment keeps the groups apart, so that clang-format doesn't sort Jolt.h after them.
#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/RegisterTypes.h>

namespace kr::sim {

bool physicsLinkProof()
{
    // Jolt allocates through function pointers that stay null until this runs.
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();

    bool created = false;
    {
        JPH::BoxShapeSettings settings(JPH::Vec3(0.5f, 0.5f, 0.5f));
        // Lives on the stack, so its reference count must never free it.
        settings.SetEmbedded();
        const JPH::ShapeSettings::ShapeResult result = settings.Create();
        created = result.IsValid() && result.Get() != nullptr;
    } // The shape is released here, before the types it was built from are unregistered.

    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    return created;
}

} // namespace kr::sim
