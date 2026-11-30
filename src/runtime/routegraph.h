// Bot route graph: stage path000.spd with "spd_" magic (version 1). Layout and search rules are RECOVERED from the PC
// 1.70 executable (work/claude/extract_20261110/FINDINGS.md sections 14, 14a, 14c):
//  - node: float3 position, float radius (+0x0C, INFERRED clearance), team tag (+0x14), incident edge list (+0x34/+0x38);
//  - edge (48 bytes): node ids, kind (+0x08; 1 = never a nearest start / goal edge), value (+0x0C) = direction
//    (0 two-way, 1 first -> second only, 2 second -> first only), team tag (+0x10), value override (+0x14, -1 = none);
//  - team tags (437AA0): -1 closed to all, -2 closed to team 0 (Black), -3 closed to team 1 (White);
//  - search 43AD60: A* with horizontal (XZ) distance as both edge cost and heuristic (454A00 with ignore-Y).
#pragma once

#include <DirectXMath.h>

#include <string>
#include <vector>

#include "bres.h"

namespace hw {

class RouteGraph {
public:
    struct Node { DirectX::XMFLOAT3 pos; float radius; int tag; std::vector<int> edges; };
    struct Edge { int a, b, kind, value, tag; };

    void Load(const Bytes& spd);  // throws std::runtime_error
    bool Empty() const { return nodes_.empty(); }
    size_t NodeCount() const { return nodes_.size(); }
    size_t EdgeCount() const { return edges_.size(); }
    const Node& NodeAt(int i) const { return nodes_[size_t(i)]; }
    // nativeTeam: 0 = Black, 1 = White (the executable's team ids).
    static bool Blocked(int tag, int nativeTeam);
    // The node of the nearest edge usable as a start / goal (kind != 1, value 0, not blocked), by XZ distance from p to
    // the segment; the nearer end of that edge. -1 if none.
    int NearestNode(DirectX::XMFLOAT3 p, int nativeTeam) const;
    // Node indices from the node nearest a to the node nearest b; empty when unreachable.
    std::vector<int> Route(DirectX::XMFLOAT3 a, DirectX::XMFLOAT3 b, int nativeTeam) const;

private:
    std::vector<Node> nodes_;
    std::vector<Edge> edges_;
};

}  // namespace hw
