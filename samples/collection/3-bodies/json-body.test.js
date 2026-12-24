// A JSON body. The mock parses it and echoes it back in "json".
test("the mock parsed the JSON", () => {
  const body = res.json().json;
  expect(body.name).toBe("Rex");
  expect(body.tags).toEqual(["dog", "good boy"]);
  expect(body.age).toBe(3);
});
test("sent as application/json", () => {
  expect(res.json().headers["content-type"]).toBe("application/json");
});
