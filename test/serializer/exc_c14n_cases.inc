/* #2499: W3C Exclusive XML Canonicalization 1.0 corpus data.
 *
 * merlin-c14n-two-09..26 (18 cases; one document, nine node-set
 * predicates, merlin-18..26 repeat them with the #default
 * InclusiveNamespaces PrefixList) and test-0..2. Expected outputs are
 * libxml2's result/c14n/exc-without-comments oracle. Exposed by the
 * W3C Exc-C14N suite tests in test_c14n.cpp. */

static const char* const kMerlinExcDoc = R"X(<?xml version="1.0"?>
<foo:Root xmlns:bar="http://example.org/bar" xmlns:baz="http://example.org/baz" xmlns:foo="http://example.org/foo" xmlns="http://example.org/" xml:lang="en-ie">
  <bar:Something>
     <foo:Something>
        <bar:Something>
           <foo:Something>
             <baz:Something />
           </foo:Something>
        </bar:Something>
     </foo:Something>
  </bar:Something>
</foo:Root>
)X";

static const char* const kMerlinExcXpath[9] = {
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and ((name() != "bar") or parent::bar:Something) and ((name() != "foo") or parent::foo:Something) and ((name() != "baz") or parent::baz:Something) and ((name() != "") or self::text()) ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and (self::text() or (namespace-uri() != "") or (string(self::node()) = namespace-uri(parent::node()))) ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and not (self::foo:Something) and (self::text() or (namespace-uri() != "") or (string(self::node()) = namespace-uri(parent::node()))) ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and (count(parent::node()/namespace::*) != count(parent::node()/namespace::* | self::node())) ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and (self::text() or (namespace-uri() != "")) ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and (count(parent::node()/namespace::*) = count(parent::node()/namespace::* | self::node())) ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and (string(self::node()) = namespace-uri(parent::node())) ])X",
    R"X((//. | //@* | //namespace::*) [ ancestor-or-self::bar:Something and (self::text() or (namespace-uri() != "") or ((name() = "") and ((count(ancestor-or-self::node()) mod 2) = 1))) ])X",
};

static const char* const kMerlinExcExpected[] = {
    R"X(<bar:Something xmlns:bar="http://example.org/bar">
     <foo:Something xmlns:foo="http://example.org/foo">
        <bar:Something>
           <foo:Something>
             <baz:Something xmlns:baz="http://example.org/baz"></baz:Something>
           </foo:Something>
        </bar:Something>
     </foo:Something>
  </bar:Something>)X",
    R"X(<bar:Something xmlns:bar="http://example.org/bar">
     
        <bar:Something>
           
             <baz:Something xmlns:baz="http://example.org/baz"></baz:Something>
           
        </bar:Something>
     
  </bar:Something>)X",
    R"X(<bar:Something>
     <foo:Something>
        <bar:Something>
           <foo:Something>
             <baz:Something></baz:Something>
           </foo:Something>
        </bar:Something>
     </foo:Something>
  </bar:Something>)X",
    R"X()X",
    R"X(<bar:Something xmlns="http://example.org/" xmlns:bar="http://example.org/bar">
     <foo:Something xmlns:foo="http://example.org/foo">
        <bar:Something>
           <foo:Something>
             <baz:Something xmlns:baz="http://example.org/baz"></baz:Something>
           </foo:Something>
        </bar:Something>
     </foo:Something>
  </bar:Something>)X",
    R"X( xmlns="http://example.org/" xmlns="http://example.org/" xmlns="http://example.org/" xmlns="http://example.org/" xmlns="http://example.org/")X",
    R"X(<bar:Something>
     <foo:Something xmlns="http://example.org/">
        <bar:Something xmlns="">
           <foo:Something xmlns="http://example.org/">
             <baz:Something xmlns=""></baz:Something>
           </foo:Something>
        </bar:Something>
     </foo:Something>
  </bar:Something>)X",
};

struct MerlinExcCase {
    const char* name;
    int xpath_index;
    const char* inclusive;   /* nullptr or the PrefixList token */
    int expected_index;
};
static const MerlinExcCase kMerlinExcCases[] = {
    {"merlin-c14n-two-09", 0, nullptr, 0},
    {"merlin-c14n-two-10", 1, nullptr, 0},
    {"merlin-c14n-two-11", 2, nullptr, 0},
    {"merlin-c14n-two-12", 3, nullptr, 1},
    {"merlin-c14n-two-13", 4, nullptr, 2},
    {"merlin-c14n-two-14", 5, nullptr, 2},
    {"merlin-c14n-two-15", 6, nullptr, 3},
    {"merlin-c14n-two-16", 7, nullptr, 3},
    {"merlin-c14n-two-17", 8, nullptr, 2},
    {"merlin-c14n-two-18", 0, "#default", 4},
    {"merlin-c14n-two-19", 1, "#default", 0},
    {"merlin-c14n-two-20", 2, "#default", 0},
    {"merlin-c14n-two-21", 3, "#default", 1},
    {"merlin-c14n-two-22", 4, "#default", 2},
    {"merlin-c14n-two-23", 5, "#default", 2},
    {"merlin-c14n-two-24", 6, "#default", 5},
    {"merlin-c14n-two-25", 7, "#default", 3},
    {"merlin-c14n-two-26", 8, "#default", 6},
};

static const char* const kTest0Xml = R"X(<!DOCTYPE doc [<!ATTLIST e9 attr CDATA "default">]>
<doc xmlns:foo="http://www.bar.org" xml:base="http://www.example.org/2002/">
   <e1   />
   <e2   ></e2>
   <e3    name = "elem3"   id="elem3"    />
   <e4    name="elem4"   id="elem4"    ></e4>
   <e5 a:attr="out" b:attr="sorted" attr2="all" attr="I'm"
       xmlns:b="http://www.ietf.org"
       xmlns:a="http://www.w3.org"
       xmlns="http://example.org"/>
   <e6 xmlns="" test="../baz" xmlns:a="http://www.w3.org">
       <e7 xmlns="http://www.ietf.org">
           <e8 xmlns="" xmlns:a="http://www.w3.org" a:foo="bar">
               <e9 xmlns="" xmlns:a="http://www.ietf.org"/>
           </e8>
       </e7>
   </e6>
</doc>
)X";
static const char* const kTest0Xpath = R"X((//. | //@* | //namespace::*)[ancestor-or-self::e6])X";
static const char* const kTest0Expected = R"X(<e6 test="../baz">
       <e7 xmlns="http://www.ietf.org">
           <e8 xmlns="" xmlns:a="http://www.w3.org" a:foo="bar">
               <e9 attr="default"></e9>
           </e8>
       </e7>
   </e6>)X";

static const char* const kTest1Xml = R"X(<!DOCTYPE doc [<!ATTLIST e9 attr CDATA "default">]>
<doc xmlns:foo="http://www.bar.org" xml:base="http://www.example.org/2002/">
   <e1   />
   <e2   ></e2>
   <e3    name = "elem3"   id="elem3"    />
   <e4    name="elem4"   id="elem4"    ></e4>
   <e5 a:attr="out" b:attr="sorted" attr2="all" attr="I'm"
       xmlns:b="http://www.ietf.org"
       xmlns:a="http://www.w3.org"
       xmlns="http://example.org"/>
   <e6 xmlns="" test="../baz" xmlns:a="http://www.w3.org">
       <e7 xmlns="http://www.ietf.org">
           <e8 xmlns="" xmlns:a="http://www.w3.org" a:foo="bar">
               <e9 xmlns="" xmlns:a="http://www.ietf.org"/>
           </e8>
       </e7>
   </e6>
</doc>
)X";
static const char* const kTest1Xpath = R"X((//. | //@* | //namespace::*)[ancestor-or-self::e6])X";
static const char* const kTest1Expected = R"X(<e6 xmlns:a="http://www.w3.org" test="../baz">
       <e7 xmlns="http://www.ietf.org">
           <e8 xmlns="" a:foo="bar">
               <e9 xmlns:a="http://www.ietf.org" attr="default"></e9>
           </e8>
       </e7>
   </e6>)X";

static const char* const kTest2Xml = R"X(<?xml version="1.0"?>
<Signature xmlns="http://www.w3.org/2000/09/xmldsig#">
  <SignedInfo>
    <ds:CanonicalizationMethod xmlns:ds="http://www.w3.org/2000/09/xmldsig#" Algorithm="http://www.w3.org/2001/10/xml-exc-c14n#"/>
    <SignatureMethod Algorithm="http://www.w3.org/2000/09/xmldsig#rsa-sha1"/>
    <Reference URI="#ndid:1234-5678-0987">
      <Transforms>
        <Transform Algorithm="http://www.w3.org/2001/10/xml-exc-c14n#"/>
      </Transforms>
      <DigestMethod Algorithm="http://www.w3.org/2000/09/xmldsig#sha1"/>
      <DigestValue>sj1VXDB2VMCU5qmva2OtDw3kKOs=</DigestValue>
    </Reference>
  </SignedInfo>
  <SignatureValue>...</SignatureValue>
  <KeyInfo>
    <X509Data>
      <X509Certificate>...</X509Certificate>
    </X509Data>
  </KeyInfo>
</Signature>
)X";
static const char* const kTest2Xpath = R"X((//. | //@* | //namespace::*) [ ancestor-or-self::ds:SignedInfo ])X";
static const char* const kTest2Expected = R"X(<SignedInfo xmlns="http://www.w3.org/2000/09/xmldsig#">
    <ds:CanonicalizationMethod xmlns:ds="http://www.w3.org/2000/09/xmldsig#" Algorithm="http://www.w3.org/2001/10/xml-exc-c14n#"></ds:CanonicalizationMethod>
    <SignatureMethod Algorithm="http://www.w3.org/2000/09/xmldsig#rsa-sha1"></SignatureMethod>
    <Reference URI="#ndid:1234-5678-0987">
      <Transforms>
        <Transform Algorithm="http://www.w3.org/2001/10/xml-exc-c14n#"></Transform>
      </Transforms>
      <DigestMethod Algorithm="http://www.w3.org/2000/09/xmldsig#sha1"></DigestMethod>
      <DigestValue>sj1VXDB2VMCU5qmva2OtDw3kKOs=</DigestValue>
    </Reference>
  </SignedInfo>)X";

