package com.titans.cast;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Finds the link in text shared from another app (often "Title https://…"). */
final class Links {
    private static final Pattern URL = Pattern.compile("https?://[^\\s\"'<>]+");

    private Links() {}

    static String firstUrl(String text) {
        if (text == null) return null;
        Matcher m = URL.matcher(text);
        if (!m.find()) return null;
        String url = m.group();
        while (!url.isEmpty() && ".,;:!?)]}".indexOf(url.charAt(url.length() - 1)) >= 0) {
            url = url.substring(0, url.length() - 1);
        }
        return url;
    }
}
