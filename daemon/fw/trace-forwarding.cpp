/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * Copyright (c) 2014-2024,  Regents of the University of California,
 *                           Arizona Board of Regents,
 *                           Colorado State University,
 *                           University Pierre & Marie Curie, Sorbonne University,
 *                           Washington University in St. Louis,
 *                           Beijing Institute of Technology,
 *                           The University of Memphis.
 *
 * This file is part of NFD (Named Data Networking Forwarding Daemon).
 * See AUTHORS.md for complete list of NFD authors and contributors.
 *
 * NFD is free software: you can redistribute it and/or modify it under the terms
 * of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * NFD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE.  See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * NFD, e.g., in COPYING.md file.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "trace-forwarding.hpp"
#include "algorithm.hpp"
#include "common/logger.hpp"

#include <algorithm>

namespace nfd::fw {

NFD_LOG_INIT(TraceForwardingStrategy);
NFD_REGISTER_STRATEGY(TraceForwardingStrategy);

TraceForwardingStrategy::TraceForwardingStrategy(Forwarder& forwarder, const Name& name)
  : Strategy(forwarder)
{
  ParsedInstanceName parsed = parseInstanceName(name);
  if (!parsed.parameters.empty()) {
    NDN_THROW(std::invalid_argument("TraceForwardingStrategy does not accept parameters"));
  }
  if (parsed.version && *parsed.version != getStrategyName()[-1].toVersion()) {
    NDN_THROW(std::invalid_argument("TraceForwardingStrategy does not support version " +
                                    std::to_string(*parsed.version)));
  }
  this->setInstanceName(makeInstanceName(name, getStrategyName()));
}

const Name&
TraceForwardingStrategy::getStrategyName()
{
  static const auto strategyName = Name("/localhost/nfd/strategy/trace-forwarding").appendVersion(1);
  return strategyName;
}

// canForwardToLegacy was removed from modern NFD. The original TraceForwardingStrategy
// used it, so the same PIT in-record / out-record conditions are kept locally.
static bool
canForwardToLegacy(const pit::Entry& pitEntry, const Face& face)
{
  auto now = time::steady_clock::now();

  bool hasUnexpiredOutRecord = std::any_of(pitEntry.out_begin(), pitEntry.out_end(),
    [&face, &now] (const pit::OutRecord& outRecord) {
      return &outRecord.getFace() == &face && outRecord.getExpiry() >= now;
    });
  if (hasUnexpiredOutRecord) {
    return false;
  }

  bool hasUnexpiredOtherInRecord = std::any_of(pitEntry.in_begin(), pitEntry.in_end(),
    [&face, &now] (const pit::InRecord& inRecord) {
      return &inRecord.getFace() != &face && inRecord.getExpiry() >= now;
    });
  if (!hasUnexpiredOtherInRecord) {
    return false;
  }

  return true;
}

static bool
canForwardToNextHop(const Face& inFace, const shared_ptr<pit::Entry>& pitEntry,
                    const fib::NextHop& nexthop)
{
  return !wouldViolateScope(inFace, pitEntry->getInterest(), nexthop.getFace()) &&
         canForwardToLegacy(*pitEntry, nexthop.getFace());
}

static bool
hasFaceForForwarding(const Face& inFace, const fib::NextHopList& nexthops,
                     const shared_ptr<pit::Entry>& pitEntry)
{
  return std::find_if(nexthops.begin(), nexthops.end(),
                      [&] (const fib::NextHop& nexthop) {
                        return canForwardToNextHop(inFace, pitEntry, nexthop);
                      }) != nexthops.end();
}

void
TraceForwardingStrategy::afterReceiveInterest(const Interest& interest, const FaceEndpoint& ingress,
                                              const shared_ptr<pit::Entry>& pitEntry)
{
  NFD_LOG_TRACE("afterReceiveInterest");

  if (hasPendingOutRecords(*pitEntry)) {
    // not a new Interest, don't forward
    return;
  }

  const tib::Entry& tibEntry = this->lookupTib(*pitEntry);
  if (tibEntry.hasNextHops()) {
    if (this->TraceForwarding(ingress.face, interest, pitEntry, tibEntry)) {
      return;
    }
  }

  const fib::Entry& fibEntry = this->lookupFib(*pitEntry);
  const fib::NextHopList& nexthops = fibEntry.getNextHops();

  // Ensure there is at least 1 Face available for forwarding
  if (!hasFaceForForwarding(ingress.face, nexthops, pitEntry)) {
    this->rejectPendingInterest(pitEntry);
    return;
  }

  // flood it
  for (const auto& nexthop : nexthops) {
    if (canForwardToNextHop(ingress.face, pitEntry, nexthop)) {
      NFD_LOG_INFO("FIB forwarding to face: " << nexthop.getFace().getId()
                   << ", prefix: " << fibEntry.getPrefix()
                   << ", name: " << interest.getName());
      this->sendInterest(interest, nexthop.getFace(), pitEntry);
    }
  }
}

void
TraceForwardingStrategy::afterReceiveNack(const lp::Nack& nack, const FaceEndpoint& ingress,
                                          const shared_ptr<pit::Entry>& pitEntry)
{
  Strategy::afterReceiveNack(nack, ingress, pitEntry);
  this->sendNacks(nack.getHeader(), pitEntry);
}

bool
TraceForwardingStrategy::TraceForwarding(const Face& inFace, const Interest& interest,
                                         const shared_ptr<pit::Entry>& pitEntry,
                                         const tib::Entry& tibEntry)
{
  const tib::NextHopList& nexthops = tibEntry.getNextHops();

  bool flagSent = false;

  // flood it
  for (const auto& nexthop : nexthops) {
    if (canForwardToNextHop(inFace, pitEntry, nexthop)) {
      flagSent = true;
      NFD_LOG_INFO("TIB forwarding to face: " << nexthop.getFace().getId()
                   << ", prefix: " << tibEntry.getPrefix()
                   << ", name: " << interest.getName());
      this->sendInterest(interest, nexthop.getFace(), pitEntry);
    }
    else {
      NFD_LOG_INFO("TIB can't forward to face: " << nexthop.getFace().getId()
                   << ", prefix: " << tibEntry.getPrefix()
                   << ", name: " << interest.getName());
    }
  }

  return flagSent;
}

} // namespace nfd::fw
