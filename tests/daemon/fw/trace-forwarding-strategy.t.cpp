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

#include "fw/trace-forwarding.hpp"

#include "tests/test-common.hpp"
#include "tests/daemon/face/dummy-face.hpp"
#include "tests/daemon/global-io-fixture.hpp"
#include "strategy-tester.hpp"

namespace nfd::tests {

using TraceForwardingStrategyTester = StrategyTester<fw::TraceForwardingStrategy>;
NFD_REGISTER_STRATEGY(TraceForwardingStrategyTester);

class TraceForwardingStrategyFixture : public GlobalIoTimeFixture
{
protected:
  TraceForwardingStrategyFixture()
    : face1(make_shared<DummyFace>())
    , face2(make_shared<DummyFace>())
    , face3(make_shared<DummyFace>())
    , face4(make_shared<DummyFace>())
  {
    faceTable.add(face1);
    faceTable.add(face2);
    faceTable.add(face3);
    faceTable.add(face4);
  }

protected:
  FaceTable faceTable;
  Forwarder forwarder{faceTable};
  TraceForwardingStrategyTester strategy{forwarder};
  Fib& fib{forwarder.getFib()};
  Tib& tib{forwarder.getTib()};
  Pit& pit{forwarder.getPit()};

  shared_ptr<DummyFace> face1;
  shared_ptr<DummyFace> face2;
  shared_ptr<DummyFace> face3;
  shared_ptr<DummyFace> face4;
};

BOOST_AUTO_TEST_SUITE(Fw)
BOOST_FIXTURE_TEST_SUITE(TestTraceForwardingStrategy, TraceForwardingStrategyFixture)

BOOST_AUTO_TEST_CASE(TibPreferredOverFib)
{
  fib::Entry& fibEntry = *fib.insert("/rv/alice").first;
  fib.addOrUpdateNextHop(fibEntry, *face2, 10);

  tib::Entry* tibEntry = tib.insert("/rv/alice").first;
  tibEntry->addNextHop(*face3, 1);

  auto interest = makeInterest("/rv/alice/file");
  auto pitEntry = pit.insert(*interest).first;
  pitEntry->insertOrUpdateInRecord(*face1, *interest);

  strategy.afterReceiveInterest(*interest, FaceEndpoint(*face1), pitEntry);

  BOOST_REQUIRE_EQUAL(strategy.sendInterestHistory.size(), 1);
  BOOST_CHECK_EQUAL(strategy.sendInterestHistory.back().outFaceId, face3->getId());
}

BOOST_AUTO_TEST_CASE(FibFallbackWhenTraceUnavailable)
{
  fib::Entry& fibEntry = *fib.insert("/rv/alice").first;
  fib.addOrUpdateNextHop(fibEntry, *face2, 10);
  fib.addOrUpdateNextHop(fibEntry, *face3, 20);

  auto interest = makeInterest("/rv/alice/file");
  auto pitEntry = pit.insert(*interest).first;
  pitEntry->insertOrUpdateInRecord(*face1, *interest);

  strategy.afterReceiveInterest(*interest, FaceEndpoint(*face1), pitEntry);

  BOOST_REQUIRE_EQUAL(strategy.sendInterestHistory.size(), 2);
  BOOST_CHECK_EQUAL(strategy.sendInterestHistory[0].outFaceId, face2->getId());
  BOOST_CHECK_EQUAL(strategy.sendInterestHistory[1].outFaceId, face3->getId());
}

BOOST_AUTO_TEST_CASE(FibFallbackWhenTibNextHopIneligible)
{
  fib::Entry& fibEntry = *fib.insert("/rv/alice").first;
  fib.addOrUpdateNextHop(fibEntry, *face2, 10);

  tib::Entry* tibEntry = tib.insert("/rv/alice").first;
  tibEntry->addNextHop(*face1, 1);

  auto interest = makeInterest("/rv/alice/file");
  auto pitEntry = pit.insert(*interest).first;
  pitEntry->insertOrUpdateInRecord(*face1, *interest);

  strategy.afterReceiveInterest(*interest, FaceEndpoint(*face1), pitEntry);

  BOOST_REQUIRE_EQUAL(strategy.sendInterestHistory.size(), 1);
  BOOST_CHECK_EQUAL(strategy.sendInterestHistory.back().outFaceId, face2->getId());
}

BOOST_AUTO_TEST_CASE(PendingOutRecordSuppressesForwarding)
{
  tib::Entry* tibEntry = tib.insert("/rv/alice").first;
  tibEntry->addNextHop(*face3, 1);

  auto interest = makeInterest("/rv/alice/file");
  auto pitEntry = pit.insert(*interest).first;
  pitEntry->insertOrUpdateInRecord(*face1, *interest);

  strategy.afterReceiveInterest(*interest, FaceEndpoint(*face1), pitEntry);
  BOOST_REQUIRE_EQUAL(strategy.sendInterestHistory.size(), 1);

  pitEntry->insertOrUpdateInRecord(*face4, *interest);
  strategy.afterReceiveInterest(*interest, FaceEndpoint(*face4), pitEntry);
  BOOST_CHECK_EQUAL(strategy.sendInterestHistory.size(), 1);
}

BOOST_AUTO_TEST_CASE(NoRouteRejectsPendingInterest)
{
  auto interest = makeInterest("/rv/alice/file");
  auto pitEntry = pit.insert(*interest).first;
  pitEntry->insertOrUpdateInRecord(*face1, *interest);

  strategy.afterReceiveInterest(*interest, FaceEndpoint(*face1), pitEntry);

  BOOST_CHECK_EQUAL(strategy.sendInterestHistory.size(), 0);
  BOOST_CHECK_EQUAL(strategy.rejectPendingInterestHistory.size(), 1);
}

BOOST_AUTO_TEST_SUITE_END() // TestTraceForwardingStrategy
BOOST_AUTO_TEST_SUITE_END() // Fw

} // namespace nfd::tests
