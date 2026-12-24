// Creates a pet and saves its id in the environment as pet_id, so "Get the pet" can use
// {{pet_id}}. Run this one first (or run the folder).
test("the pet was created", () => {
  expect(res.status).toBe(201);
  expect(res.json().name).toBe("Rex");
  expect(res.headers.get("Location")).toBe("/pets/" + res.json().id);
});
env.set("pet_id", String(res.json().id));
