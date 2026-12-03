# Small changes to the pinned CUI, made in its fetched sources at configure time. Each one replaces an
# exact piece of text and stops the configure when neither that text nor its replacement is found, so a CUI update that moves
# the code is noticed, not silently built without the change.
function(dfm_cui_replace file before after)
  file(READ "${cui_SOURCE_DIR}/${file}" text)
  string(FIND "${text}" "${after}" done)
  if(done GREATER -1)
    return()
  endif()
  string(FIND "${text}" "${before}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "cmake/cui-patches.cmake: ${file} no longer has the text it changes; update the patch for this CUI")
  endif()
  string(REPLACE "${before}" "${after}" text "${text}")
  file(WRITE "${cui_SOURCE_DIR}/${file}" "${text}")
endfunction()

# Glass (src/glass.c): clear to the background colour's own alpha, premultiplied as the renderer blends, so a see-through
# background leaves the window's alpha low and DWM shows the backdrop. An opaque background clears as before.
dfm_cui_replace(src/render/cui_render_gl.c
  "r->gl.ClearColor(dd->clear_color.r / 255.0f, dd->clear_color.g / 255.0f, dd->clear_color.b / 255.0f, 1.0f);"
  "{ float ca_ = dd->clear_color.a / 255.0f; r->gl.ClearColor(dd->clear_color.r / 255.0f * ca_, dd->clear_color.g / 255.0f * ca_, dd->clear_color.b / 255.0f * ca_, ca_); }")
