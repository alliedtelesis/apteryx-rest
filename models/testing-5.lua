local apteryx = require('apteryx')

local function add_user(input)
    if input.name == nil or input.age == nil then
        return false, "name and age are required"
    end
    if apteryx.get("/t5/users/" .. input.name) then
        return false, { code = "exists", message = "user exists" }, 409
    end
    apteryx.set("/t5/users/" .. input.name, input.age)
    return true
end

local function get_user(input, _, method)
    local age = input.name and apteryx.get("/t5/users/" .. input.name)
    if age == nil then
        return false, { code = "not-found" }, 404
    end
    return { name = input.name, age = age, method = method }
end

local function set_age(input, path)
    local name = path:match("^/t5:test/people/([^/]+)/set%-age$")
    apteryx.set("/t5:test/people/" .. name .. "/age", input.age)
    return true
end

return {
    { path="/operations/t5:add-user", methods={"POST"}, handler=add_user,
      bindings={
          { method="POST", url="/api/test5/users", body="*" },
          { method="PUT", url="/api/test5/users/{name}/age", body="age" },
      } },
    { path="/operations/t5:get-user", methods={"POST"}, handler=get_user,
      bindings={
          { method="GET", url="/api/test5/users/{name}" },
          { method="GET", url="/api/test5/users/me" },
          -- Invalid: {nobody} is not in the URL
          { method="GET", url="/api/test5/bad/{x}", keys={"nobody"} },
      } },
    { path="/t5:test/people/*/set-age", methods={"POST"}, handler=set_age,
      bindings={
          { method="POST", url="/api/test5/people/{name}/age", body="age", keys={"name"} },
      } },
}
