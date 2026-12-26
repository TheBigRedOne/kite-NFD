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

#include "tests/test-common.hpp"
#include "tests/daemon/global-io-fixture.hpp"
#include "tests/daemon/face/dummy-face.hpp"

#include <ndn-cxx/kite/kite-common.hpp>

namespace nfd::tests {

BOOST_AUTO_TEST_SUITE(Table)
BOOST_FIXTURE_TEST_SUITE(TestTibLookup, GlobalIoFixture)

BOOST_AUTO_TEST_CASE(ProducerPrefixMatchesConsumerInterest)
{
  NameTree nameTree;
  Tib tib(nameTree);
  auto face = make_shared<DummyFace>();

  tib::Entry* entry = tib.insert("/rv/alice").first;
  entry->addNextHop(*face, 1);

  const tib::Entry& consumerMatch = tib.findLongestPrefixMatch("/rv/alice/file");
  BOOST_CHECK_EQUAL(consumerMatch.getPrefix(), "/rv/alice");
  BOOST_CHECK(consumerMatch.hasNextHop(*face));

  Name requestName("/rv");
  requestName.append(ndn::kite::KITE_KEYWORD);
  requestName.append("alice");
  requestName.append(name::Component::fromNumber(1, tlv::SequenceNumNameComponent));
  static const uint8_t digest[32]{};
  requestName.append(name::Component(tlv::ParametersSha256DigestComponent, digest));

  const tib::Entry& requestMatch = tib.findLongestPrefixMatch(requestName);
  BOOST_CHECK(!requestMatch.hasNextHops());
}

BOOST_AUTO_TEST_SUITE_END() // TestTibLookup
BOOST_AUTO_TEST_SUITE_END() // Table

} // namespace nfd::tests
