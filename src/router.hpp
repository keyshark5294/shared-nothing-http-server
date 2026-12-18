#pragma once

#include "storage.hpp"

#include <atomic>
#include <variant>

using Route = std::variant<Response, Command, Page>;
Route route(const Request& request, std::atomic<Id>& nextId);
