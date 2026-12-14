// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Task 1's stub (M4): a graph with no nodes, whose every query finds nothing. Task 2 replaces it.
#include "bots/NavGraph.hpp"

#include <limits>
#include <utility>

namespace kr::bots {

struct NavGraph::Impl {
    NavBuildStats stats;
};

struct NavQuery::Impl {
    std::shared_ptr<const NavGraph> graph;
};

NavGraph::NavGraph(const sim::ArenaDef&, const sim::HandlingDef&, const NavConfig&) : impl_(std::make_unique<Impl>()) {}

NavGraph::~NavGraph() = default;

int NavGraph::nodeCount() const
{
    return 0;
}

core::Vec3 NavGraph::centroid(uint16_t) const
{
    return {};
}

uint16_t NavGraph::nextHop(uint16_t, uint16_t) const
{
    return kNoNode;
}

float NavGraph::distance(uint16_t, uint16_t) const
{
    return std::numeric_limits<float>::infinity();
}

core::Vec3 NavGraph::portal(uint16_t, uint16_t) const
{
    return {};
}

float NavGraph::pathDistance(core::Vec3, uint16_t, core::Vec3, uint16_t) const
{
    return std::numeric_limits<float>::infinity();
}

const NavBuildStats& NavGraph::stats() const
{
    return impl_->stats;
}

uint64_t NavGraph::digest() const
{
    return 0;
}

NavQuery::NavQuery(std::shared_ptr<const NavGraph> graph) : impl_(std::make_unique<Impl>(Impl{std::move(graph)})) {}

NavQuery::~NavQuery() = default;

const NavGraph& NavQuery::graph() const
{
    return *impl_->graph;
}

uint16_t NavQuery::nodeAt(core::Vec3)
{
    return kNoNode;
}

uint16_t NavQuery::nearestNode(core::Vec3, float, core::Vec3*)
{
    return kNoNode;
}

bool NavQuery::clearLine(core::Vec3, core::Vec3)
{
    return false;
}

float NavQuery::edgeDistance(core::Vec3, float)
{
    return 0.0f;
}

} // namespace kr::bots
