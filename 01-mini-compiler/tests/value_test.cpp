#include <string>

#include "mini/value.h"
#include "test_framework.h"

TEST(value_constructors_and_type_predicates) {
  const mini::Value nil = mini::makeNil();
  const mini::Value flag = mini::makeBool(true);
  const mini::Value number = mini::makeNumber(42.5);
  const mini::Value text = mini::makeString("hi");

  CHECK_TRUE(mini::isNil(nil));
  CHECK_TRUE(mini::isBool(flag));
  CHECK_TRUE(mini::isNumber(number));
  CHECK_TRUE(mini::isString(text));

  CHECK_FALSE(mini::isBool(nil));
  CHECK_FALSE(mini::isNumber(flag));
  CHECK_FALSE(mini::isString(number));
  CHECK_FALSE(mini::isNil(text));
}

TEST(value_type_names) {
  CHECK_EQ(std::string(mini::typeName(mini::makeNil())), std::string("nil"));
  CHECK_EQ(std::string(mini::typeName(mini::makeBool(false))), std::string("bool"));
  CHECK_EQ(std::string(mini::typeName(mini::makeNumber(1.0))), std::string("number"));
  CHECK_EQ(std::string(mini::typeName(mini::makeString("s"))), std::string("string"));
}

TEST(value_equality) {
  CHECK_TRUE(mini::valuesEqual(mini::makeNil(), mini::makeNil()));
  CHECK_TRUE(mini::valuesEqual(mini::makeBool(true), mini::makeBool(true)));
  CHECK_FALSE(mini::valuesEqual(mini::makeBool(true), mini::makeBool(false)));
  CHECK_TRUE(mini::valuesEqual(mini::makeNumber(3.0), mini::makeNumber(3.0)));
  CHECK_FALSE(mini::valuesEqual(mini::makeNumber(3.0), mini::makeNumber(4.0)));
  CHECK_TRUE(mini::valuesEqual(mini::makeString("ab"), mini::makeString("ab")));
  CHECK_FALSE(mini::valuesEqual(mini::makeString("ab"), mini::makeString("ac")));

  // 不同类型视为不相等
  CHECK_FALSE(mini::valuesEqual(mini::makeNumber(1.0), mini::makeBool(true)));
  CHECK_FALSE(mini::valuesEqual(mini::makeNil(), mini::makeBool(false)));
  CHECK_FALSE(mini::valuesEqual(mini::makeString("1"), mini::makeNumber(1.0)));
}

TEST(value_to_string) {
  CHECK_EQ(mini::toString(mini::makeNil()), std::string("nil"));
  CHECK_EQ(mini::toString(mini::makeBool(true)), std::string("true"));
  CHECK_EQ(mini::toString(mini::makeBool(false)), std::string("false"));
  CHECK_EQ(mini::toString(mini::makeNumber(55.0)), std::string("55"));
  CHECK_EQ(mini::toString(mini::makeNumber(3628800.0)),
           std::string("3628800"));
  CHECK_EQ(mini::toString(mini::makeNumber(-3628800.0)),
           std::string("-3628800"));
  CHECK_EQ(mini::toString(mini::makeNumber(3.5)), std::string("3.5"));
  CHECK_EQ(mini::toString(mini::makeString("hi")), std::string("hi"));
}
