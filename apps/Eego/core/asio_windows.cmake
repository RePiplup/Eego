# Boost 1.82 IOCP uses a second thread to select on pending sockets.
# Do not let closesocket invalidate its fd_set while Windows is inside select.
# Apply to the build tree only, keeping the pinned source archive pristine.
set(asio_detail "boost/asio/detail")
set(asio_overlay "${CMAKE_CURRENT_BINARY_DIR}/asio-windows")
function(eego_asio_header name)
  set(input "${BOOST_ROOT}/${asio_detail}/${name}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
  file(READ "${input}" body)
  if(name STREQUAL "select_reactor.hpp")
    string(REPLACE "mutex mutex_;" "mutex mutex_, selecting_;" body "${body}")
  else()
    # Take selecting_ before releasing mutex_, and release it before retaking
    # mutex_. The close side wakes select while holding mutex_, then waits for
    # this select call to finish. No new select can start during deregistration.
    string(REPLACE "lock.unlock();\n\n  // Block on the select"
      "boost::asio::detail::mutex::scoped_lock selecting(selecting_);\n  lock.unlock();\n\n  // Block on the select" body "${body}")
    string(REPLACE "// Reset the interrupter." "selecting.unlock();\n  // Reset the interrupter." body "${body}")
    string(REPLACE "cancel_ops_unlocked(descriptor, boost::asio::error::operation_aborted);\n}\n\nvoid select_reactor::deregister_internal_descriptor"
      "cancel_ops_unlocked(descriptor, boost::asio::error::operation_aborted);\n  interrupter_.interrupt();\n  boost::asio::detail::mutex::scoped_lock drained(selecting_);\n}\n\nvoid select_reactor::deregister_internal_descriptor" body "${body}")
    if(NOT body MATCHES "drained[(]" OR NOT body MATCHES "selecting[(]" OR NOT body MATCHES "selecting.unlock")
      message(FATAL_ERROR "Review select_reactor patch for this Boost version")
    endif()
  endif()
  file(CONFIGURE OUTPUT "${asio_overlay}/${asio_detail}/${name}" CONTENT "${body}" @ONLY)
endfunction()
eego_asio_header(select_reactor.hpp)
eego_asio_header(impl/select_reactor.ipp)
include_directories(BEFORE "${asio_overlay}")
