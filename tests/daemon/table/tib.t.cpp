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

#include "table/tib.hpp"
#include "table/cleanup.hpp"
#include "table/pit.hpp"
#include "common/global.hpp"

#include "tests/test-common.hpp"
#include "tests/daemon/global-io-fixture.hpp"
#include "tests/daemon/face/dummy-face.hpp"

#include <ndn-cxx/util/concepts.hpp>

namespace nfd::tests {

using namespace nfd::tib;

NDN_CXX_ASSERT_FORWARD_ITERATOR(Tib::const_iterator);

BOOST_AUTO_TEST_SUITE(Table)
BOOST_FIXTURE_TEST_SUITE(TestTib, GlobalIoTimeFixture)

BOOST_AUTO_TEST_CASE(InitialTraceStateInstallation)
{
  NameTree nameTree;
  Tib tib(nameTree);
  auto face1 = make_shared<DummyFace>();

  Name prefix("/rv/alice/photo");
  Entry& entry = *tib.insert(prefix).first;

  BOOST_CHECK_EQUAL(tib.size(), 1);
  BOOST_CHECK_EQUAL(entry.getPrefix(), prefix);
  BOOST_CHECK_EQUAL(entry.hasNextHops(), false);

  // Original SendTrace starts at sequence 1; judgeAndUpdateSeq accepts only seq > m_seq.
  BOOST_CHECK_EQUAL(entry.judgeAndUpdateSeq(1), true);
  entry.addNextHop(*face1, 1);

  BOOST_REQUIRE_EQUAL(entry.getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(&entry.getNextHops().front().getFace(), face1.get());
  BOOST_CHECK_EQUAL(entry.getNextHops().front().getCost(), 1);
  BOOST_CHECK_EQUAL(entry.hasNextHop(*face1), true);
}

BOOST_AUTO_TEST_CASE(AcceptStrictlyNewerSequence)
{
  NameTree nameTree;
  Tib tib(nameTree);
  auto face1 = make_shared<DummyFace>();
  auto face2 = make_shared<DummyFace>();

  Entry& entry = *tib.insert("/rv/alice/photo").first;
  BOOST_REQUIRE_EQUAL(entry.judgeAndUpdateSeq(1), true);
  entry.addNextHop(*face1, 1);

  BOOST_CHECK_EQUAL(entry.judgeAndUpdateSeq(2), true);
  entry.addNextHop(*face2, 1);

  BOOST_REQUIRE_EQUAL(entry.getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(&entry.getNextHops().front().getFace(), face2.get());
}

BOOST_AUTO_TEST_CASE(RejectEqualOrOlderSequence)
{
  NameTree nameTree;
  Tib tib(nameTree);
  auto face1 = make_shared<DummyFace>();
  auto face2 = make_shared<DummyFace>();

  Entry& entry = *tib.insert("/rv/alice/photo").first;
  BOOST_REQUIRE_EQUAL(entry.judgeAndUpdateSeq(3), true);
  entry.addNextHop(*face1, 1);

  BOOST_CHECK_EQUAL(entry.judgeAndUpdateSeq(3), false);
  BOOST_CHECK_EQUAL(entry.judgeAndUpdateSeq(2), false);
  BOOST_CHECK_EQUAL(entry.judgeAndUpdateSeq(0), false);

  // Original updateTib installs a nexthop only when judgeAndUpdateSeq returns true.
  BOOST_REQUIRE_EQUAL(entry.getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(&entry.getNextHops().front().getFace(), face1.get());
  BOOST_CHECK_EQUAL(entry.hasNextHop(*face2), false);
}

BOOST_AUTO_TEST_CASE(ReplacePreviousNextHop)
{
  NameTree nameTree;
  Tib tib(nameTree);
  auto face1 = make_shared<DummyFace>();
  auto face2 = make_shared<DummyFace>();

  Entry& entry = *tib.insert("/rv/alice/photo").first;
  BOOST_REQUIRE_EQUAL(entry.judgeAndUpdateSeq(1), true);
  entry.addNextHop(*face1, 1);
  BOOST_CHECK_EQUAL(entry.hasNextHop(*face1), true);

  BOOST_REQUIRE_EQUAL(entry.judgeAndUpdateSeq(2), true);
  entry.addNextHop(*face2, 1);

  // Original addNextHop keeps only one nexthop.
  BOOST_REQUIRE_EQUAL(entry.getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(&entry.getNextHops().front().getFace(), face2.get());
  BOOST_CHECK_EQUAL(entry.hasNextHop(*face1), false);
  BOOST_CHECK_EQUAL(entry.hasNextHop(*face2), true);
}

BOOST_AUTO_TEST_CASE(NextHopExpirationAndTimerCancellation)
{
  NameTree nameTree;
  Tib tib(nameTree);
  auto face1 = make_shared<DummyFace>();
  auto face2 = make_shared<DummyFace>();

  Entry& entry = *tib.insert("/rv/alice/photo").first;
  BOOST_REQUIRE_EQUAL(entry.judgeAndUpdateSeq(1), true);
  entry.addNextHop(*face1, 1);

  size_t nExpired = 0;
  entry.setNextHopTimer(*face1, getScheduler().schedule(1_s, [&] { ++nExpired; }));

  this->advanceClocks(100_ms, 9);
  BOOST_CHECK_EQUAL(nExpired, 0);

  this->advanceClocks(100_ms, 1);
  BOOST_CHECK_EQUAL(nExpired, 1);

  // Replacing the nexthop cancels the previous timer.
  BOOST_REQUIRE_EQUAL(entry.judgeAndUpdateSeq(2), true);
  entry.addNextHop(*face1, 1);
  entry.setNextHopTimer(*face1, getScheduler().schedule(1_s, [&] { ++nExpired; }));
  entry.addNextHop(*face2, 1);

  this->advanceClocks(1_s);
  BOOST_CHECK_EQUAL(nExpired, 1);

  entry.setNextHopTimer(*face2, getScheduler().schedule(1_s, [&] { ++nExpired; }));
  entry.cancelNextHopTimer(*face2);
  this->advanceClocks(1_s);
  BOOST_CHECK_EQUAL(nExpired, 1);

  entry.setNextHopTimer(*face2, getScheduler().schedule(1_s, [&] { ++nExpired; }));
  entry.cancelAllNextHopTimers();
  this->advanceClocks(1_s);
  BOOST_CHECK_EQUAL(nExpired, 1);
}

BOOST_AUTO_TEST_CASE(RemoveNextHopResetsSequenceWhenEmpty)
{
  NameTree nameTree;
  Tib tib(nameTree);
  auto face1 = make_shared<DummyFace>();

  Entry& entry = *tib.insert("/rv/alice/photo").first;
  BOOST_REQUIRE_EQUAL(entry.judgeAndUpdateSeq(5), true);
  entry.addNextHop(*face1, 1);

  tib.removeNextHop(entry, *face1);
  BOOST_CHECK_EQUAL(tib.size(), 0);
  BOOST_CHECK(tib.findExactMatch("/rv/alice/photo") == nullptr);

  // After the last nexthop is removed, original removeNextHop resets m_seq to 0.
  Entry& entry2 = *tib.insert("/rv/alice/photo").first;
  BOOST_CHECK_EQUAL(entry2.judgeAndUpdateSeq(1), true);
}

BOOST_AUTO_TEST_CASE(FaceRemovalCleanup)
{
  NameTree nameTree;
  Fib fib(nameTree);
  Tib tib(nameTree);
  Pit pit(nameTree);
  auto face1 = make_shared<DummyFace>();
  auto face2 = make_shared<DummyFace>();

  Entry& entryA = *tib.insert("/rv/alice/photo").first;
  BOOST_REQUIRE_EQUAL(entryA.judgeAndUpdateSeq(1), true);
  entryA.addNextHop(*face1, 1);
  entryA.setNextHopTimer(*face1, getScheduler().schedule(10_s, [] {}));

  Entry& entryB = *tib.insert("/rv/alice/video").first;
  BOOST_REQUIRE_EQUAL(entryB.judgeAndUpdateSeq(1), true);
  entryB.addNextHop(*face2, 1);

  BOOST_CHECK_EQUAL(tib.size(), 2);

  cleanupOnFaceRemoval(nameTree, fib, tib, pit, *face1);

  BOOST_CHECK_EQUAL(tib.size(), 1);
  BOOST_CHECK(tib.findExactMatch("/rv/alice/photo") == nullptr);
  BOOST_REQUIRE(tib.findExactMatch("/rv/alice/video") != nullptr);
  BOOST_CHECK_EQUAL(tib.findExactMatch("/rv/alice/video")->hasNextHop(*face2), true);
}

BOOST_AUTO_TEST_CASE(LongestPrefixMatchAndLifecycle)
{
  NameTree nameTree;
  Tib tib(nameTree);

  BOOST_CHECK_EQUAL(tib.size(), 0);
  BOOST_CHECK_EQUAL(tib.findLongestPrefixMatch("/rv/alice/photo").getPrefix(), "/");

  auto insertRoot = tib.insert("/");
  BOOST_CHECK_EQUAL(insertRoot.second, true);
  auto insertA = tib.insert("/rv/alice");
  BOOST_CHECK_EQUAL(insertA.second, true);
  auto insertA2 = tib.insert("/rv/alice");
  BOOST_CHECK_EQUAL(insertA2.second, false);
  BOOST_CHECK_EQUAL(tib.size(), 2);

  BOOST_CHECK_EQUAL(tib.findLongestPrefixMatch("/rv/alice/photo").getPrefix(), "/rv/alice");
  BOOST_CHECK_EQUAL(tib.findLongestPrefixMatch("/rv/bob").getPrefix(), "/");

  tib.erase("/rv/alice");
  BOOST_CHECK_EQUAL(tib.size(), 1);
  BOOST_CHECK_EQUAL(tib.findLongestPrefixMatch("/rv/alice/photo").getPrefix(), "/");

  tib.erase(*insertRoot.first);
  BOOST_CHECK_EQUAL(tib.size(), 0);
  BOOST_CHECK_EQUAL(tib.findLongestPrefixMatch("/rv/alice").getPrefix(), "/");
}

BOOST_AUTO_TEST_CASE(LongestPrefixMatchWithPitEntry)
{
  NameTree nameTree;
  Tib tib(nameTree);
  tib.insert("/rv/alice");

  Pit pit(nameTree);
  auto interest = makeInterest("/rv/alice/photo/1");
  shared_ptr<pit::Entry> pitEntry = pit.insert(*interest).first;

  BOOST_CHECK_EQUAL(tib.findLongestPrefixMatch(*pitEntry).getPrefix(), "/rv/alice");
  BOOST_REQUIRE(tib.findExactMatch(*pitEntry) == nullptr);
}

BOOST_AUTO_TEST_SUITE_END() // TestTib
BOOST_AUTO_TEST_SUITE_END() // Table

} // namespace nfd::tests
