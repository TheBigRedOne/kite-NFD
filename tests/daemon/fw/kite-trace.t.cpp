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

#include "fw/forwarder.hpp"
#include "fw/unsolicited-data-policy.hpp"

#include "tests/test-common.hpp"
#include "tests/daemon/global-io-fixture.hpp"
#include "tests/daemon/face/dummy-face.hpp"

#include <ndn-cxx/kite/kite-common.hpp>

namespace nfd::tests {

static Name
makeKiteTraceName(uint64_t seq, const PartialName& producerSuffix = PartialName("/alice"))
{
  Name name("/rv");
  name.append(ndn::kite::KITE_KEYWORD);
  name.append(producerSuffix);
  name.append(name::Component::fromNumber(seq, tlv::SequenceNumNameComponent));
  static const uint8_t digest[32]{};
  name.append(name::Component(tlv::ParametersSha256DigestComponent, digest));
  return name;
}

static shared_ptr<Interest>
makeKiteRequest(uint64_t seq, time::milliseconds lifetime = ndn::DEFAULT_INTEREST_LIFETIME,
                std::optional<Interest::Nonce> nonce = std::nullopt)
{
  return makeInterest(makeKiteTraceName(seq), false, lifetime, nonce);
}

static shared_ptr<Data>
makeKiteAck(const Name& name, time::milliseconds freshness = 0_ms)
{
  auto data = make_shared<Data>(name);
  data->setContentType(tlv::ContentType_KiteAck);
  data->setFreshnessPeriod(freshness);
  return signData(data);
}

class KiteTraceFixture : public GlobalIoTimeFixture
{
protected:
  template<typename ...Args>
  shared_ptr<DummyFace>
  addFace(Args&&... args)
  {
    auto face = make_shared<DummyFace>(std::forward<Args>(args)...);
    faceTable.add(face);
    return face;
  }

  void
  installRvRoute(Face& rvFace)
  {
    fib::Entry* entry = fib.insert("/rv").first;
    fib.addOrUpdateNextHop(*entry, rvFace, 0);
  }

protected:
  FaceTable faceTable;
  Forwarder forwarder{faceTable};
  Fib& fib{forwarder.getFib()};
  Tib& tib{forwarder.getTib()};
  Cs& cs{forwarder.getCs()};
};

BOOST_AUTO_TEST_SUITE(Fw)
BOOST_FIXTURE_TEST_SUITE(TestKiteTrace, KiteTraceFixture)

BOOST_AUTO_TEST_CASE(InstallTraceIntoTib)
{
  auto producer = addFace();
  auto rv = addFace();
  installRvRoute(*rv);

  auto request = makeKiteRequest(1, 1500_ms);
  producer->receiveInterest(*request);
  this->advanceClocks(10_ms, 50_ms);
  BOOST_REQUIRE_EQUAL(rv->sentInterests.size(), 1);

  rv->receiveData(*makeKiteAck(request->getName()));
  this->advanceClocks(10_ms, 50_ms);

  const tib::Entry* entry = tib.findExactMatch("/rv/alice");
  BOOST_REQUIRE(entry != nullptr);
  BOOST_REQUIRE_EQUAL(entry->getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(entry->getNextHops().front().getFace().getId(), producer->getId());
  BOOST_CHECK_EQUAL(cs.size(), 0);
  BOOST_CHECK(!fib.findLongestPrefixMatch("/rv/alice").hasNextHop(*producer));
  BOOST_CHECK_EQUAL(producer->sentData.size(), 1);
}

BOOST_AUTO_TEST_CASE(NewerTraceReplacesNextHop)
{
  auto producer1 = addFace();
  auto producer2 = addFace();
  auto rv = addFace();
  installRvRoute(*rv);

  auto request1 = makeKiteRequest(1);
  producer1->receiveInterest(*request1);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(request1->getName()));
  this->advanceClocks(10_ms, 50_ms);

  auto request2 = makeKiteRequest(2);
  producer2->receiveInterest(*request2);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(request2->getName()));
  this->advanceClocks(10_ms, 50_ms);

  const tib::Entry* entry = tib.findExactMatch("/rv/alice");
  BOOST_REQUIRE(entry != nullptr);
  BOOST_REQUIRE_EQUAL(entry->getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(entry->getNextHops().front().getFace().getId(), producer2->getId());
}

BOOST_AUTO_TEST_CASE(EqualOrOlderSeqLeavesTraceUnchanged)
{
  auto producer1 = addFace();
  auto producer2 = addFace();
  auto rv = addFace();
  installRvRoute(*rv);

  auto request2 = makeKiteRequest(2);
  producer1->receiveInterest(*request2);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(request2->getName()));
  this->advanceClocks(10_ms, 50_ms);

  auto equalReq = makeKiteRequest(2);
  producer2->receiveInterest(*equalReq);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(equalReq->getName()));
  this->advanceClocks(10_ms, 50_ms);

  auto olderReq = makeKiteRequest(1);
  producer2->receiveInterest(*olderReq);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(olderReq->getName()));
  this->advanceClocks(10_ms, 50_ms);

  const tib::Entry* entry = tib.findExactMatch("/rv/alice");
  BOOST_REQUIRE(entry != nullptr);
  BOOST_REQUIRE_EQUAL(entry->getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(entry->getNextHops().front().getFace().getId(), producer1->getId());
}

BOOST_AUTO_TEST_CASE(LifetimeDerivedFromPitRequest)
{
  auto producer = addFace();
  auto rv = addFace();
  installRvRoute(*rv);

  auto request = makeKiteRequest(1, 800_ms);
  producer->receiveInterest(*request);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(request->getName()));
  this->advanceClocks(10_ms, 50_ms);

  BOOST_REQUIRE(tib.findExactMatch("/rv/alice") != nullptr);

  this->advanceClocks(100_ms, 700_ms);
  BOOST_CHECK(tib.findExactMatch("/rv/alice") != nullptr);

  this->advanceClocks(50_ms, 200_ms);
  BOOST_CHECK(tib.findExactMatch("/rv/alice") == nullptr);
}

BOOST_AUTO_TEST_CASE(ExpiredInRecordDoesNotInstallTrace)
{
  auto producerShort = addFace();
  auto producerLong = addFace();
  auto rv = addFace();
  installRvRoute(*rv);

  auto shortReq = makeKiteRequest(1, 200_ms, 1);
  producerShort->receiveInterest(*shortReq);
  this->advanceClocks(10_ms, 20_ms);

  auto longReq = makeKiteRequest(1, 4_s, 2);
  producerLong->receiveInterest(*longReq);
  this->advanceClocks(10_ms, 20_ms);

  this->advanceClocks(50_ms, 250_ms);

  rv->receiveData(*makeKiteAck(shortReq->getName()));
  this->advanceClocks(10_ms, 50_ms);

  const tib::Entry* entry = tib.findExactMatch("/rv/alice");
  BOOST_REQUIRE(entry != nullptr);
  BOOST_REQUIRE_EQUAL(entry->getNextHops().size(), 1);
  BOOST_CHECK_EQUAL(entry->getNextHops().front().getFace().getId(), producerLong->getId());
  BOOST_CHECK(!entry->hasNextHop(*producerShort));
}

BOOST_AUTO_TEST_CASE(TraceAckIsNotCachedAndCannotCsHit)
{
  auto producer = addFace();
  auto rv = addFace();
  installRvRoute(*rv);

  auto request = makeKiteRequest(1);
  producer->receiveInterest(*request);
  this->advanceClocks(10_ms, 50_ms);
  rv->receiveData(*makeKiteAck(request->getName()));
  this->advanceClocks(10_ms, 50_ms);

  BOOST_CHECK_EQUAL(cs.size(), 0);
  BOOST_CHECK_EQUAL(forwarder.getCounters().nCsHits, 0);

  auto request2 = makeKiteRequest(1, ndn::DEFAULT_INTEREST_LIFETIME, 99);
  producer->receiveInterest(*request2);
  this->advanceClocks(10_ms, 50_ms);

  BOOST_CHECK_EQUAL(forwarder.getCounters().nCsHits, 0);
  BOOST_CHECK_GE(forwarder.getCounters().nCsMisses, 2);
  BOOST_CHECK_EQUAL(cs.size(), 0);
}

BOOST_AUTO_TEST_CASE(UnsolicitedTraceAckFollowsPolicy)
{
  auto rv = addFace();
  auto dropData = makeKiteAck(makeKiteTraceName(1), 1_s);

  rv->receiveData(*dropData);
  this->advanceClocks(10_ms, 50_ms);
  BOOST_CHECK_EQUAL(cs.size(), 0);
  BOOST_CHECK_EQUAL(tib.size(), 0);

  forwarder.setUnsolicitedDataPolicy(make_unique<fw::AdmitAllUnsolicitedDataPolicy>());
  auto cacheData = makeKiteAck(makeKiteTraceName(2), 1_s);
  rv->receiveData(*cacheData);
  this->advanceClocks(10_ms, 50_ms);

  BOOST_CHECK_EQUAL(cs.size(), 1);
  bool found = false;
  cs.find(Interest(cacheData->getName()),
          [&] (const Interest&, const Data&) { found = true; },
          [&] (const Interest&) { found = false; });
  this->advanceClocks(1_ms);
  BOOST_CHECK(found);
  BOOST_CHECK_EQUAL(tib.size(), 0);
}

BOOST_AUTO_TEST_CASE(NonTraceNameWithKiteAckContentTypeIsNotTrace)
{
  auto consumer = addFace();
  auto producer = addFace();

  fib::Entry* entry = fib.insert("/A").first;
  fib.addOrUpdateNextHop(*entry, *producer, 0);

  auto interest = makeInterest("/A/file");
  consumer->receiveInterest(*interest);
  this->advanceClocks(10_ms, 50_ms);
  BOOST_REQUIRE_EQUAL(producer->sentInterests.size(), 1);

  auto data = make_shared<Data>("/A/file");
  data->setContentType(tlv::ContentType_KiteAck);
  data->setFreshnessPeriod(1_s);
  signData(*data);
  producer->receiveData(*data);
  this->advanceClocks(10_ms, 50_ms);

  BOOST_CHECK_EQUAL(consumer->sentData.size(), 1);
  BOOST_CHECK_EQUAL(cs.size(), 1);
  BOOST_CHECK_EQUAL(tib.size(), 0);

  auto interest2 = makeInterest("/A/file", false, std::nullopt, 7);
  consumer->receiveInterest(*interest2);
  this->advanceClocks(10_ms, 50_ms);
  BOOST_CHECK_EQUAL(forwarder.getCounters().nCsHits, 1);
  BOOST_CHECK_EQUAL(consumer->sentData.size(), 2);
}

BOOST_AUTO_TEST_CASE(OrdinaryDataAndBestRouteUnaffected)
{
  auto consumer = addFace();
  auto producer = addFace();
  auto other = addFace();

  fib::Entry* entry = fib.insert("/A").first;
  fib.addOrUpdateNextHop(*entry, *producer, 10);
  fib.addOrUpdateNextHop(*entry, *other, 20);

  tib::Entry* tibEntry = tib.insert("/A").first;
  tibEntry->addNextHop(*other, 1);

  auto interest = makeInterest("/A/file");
  consumer->receiveInterest(*interest);
  this->advanceClocks(10_ms, 50_ms);

  BOOST_REQUIRE_EQUAL(producer->sentInterests.size(), 1);
  BOOST_CHECK_EQUAL(other->sentInterests.size(), 0);
  BOOST_CHECK_EQUAL(producer->sentInterests.front().getName(), "/A/file");

  producer->receiveData(*makeData("/A/file"));
  this->advanceClocks(10_ms, 50_ms);

  BOOST_CHECK_EQUAL(consumer->sentData.size(), 1);
  BOOST_CHECK_EQUAL(cs.size(), 1);

  auto interest2 = makeInterest("/A/file", false, std::nullopt, 7);
  consumer->receiveInterest(*interest2);
  this->advanceClocks(10_ms, 50_ms);
  BOOST_CHECK_EQUAL(forwarder.getCounters().nCsHits, 1);
  BOOST_CHECK_EQUAL(consumer->sentData.size(), 2);
}

BOOST_AUTO_TEST_SUITE_END() // TestKiteTrace
BOOST_AUTO_TEST_SUITE_END() // Fw

} // namespace nfd::tests
