#!/usr/local/bin/python
# -*- coding: utf-8 -*-

# ------------------------------------------------------------------------------

# A couple of random helpers for XML DOM parsing.

# ------------------------------------------------------------------------------

# get first direct children (None if doesn't exist)
def getFirstChild(parent, tagName):
	for child in parent.childNodes:
		if child.nodeType == child.ELEMENT_NODE:
			if child.tagName == tagName:
				return child;
	return None;

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

# get all direct chilren ([] if doesn't exist)
def getAllChildren(parent, tagName):
	children = [];
	for child in parent.childNodes:
		if child.nodeType == child.ELEMENT_NODE:
			if child.tagName == tagName:
				children.append(child);
	return children;

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def getElemText(element):
	if len(element.childNodes) == 0:
		return '';
	else:
		if len(element.childNodes) == 1 and element.childNodes[0].nodeType == element.childNodes[0].TEXT_NODE:
			return element.childNodes[0].data;
		else:
			return '';

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def getElemTextAsInt(element, failVal):
	s = getElemText(element);
	try:
		v = int(s);
		return v;
	except:
		pass;
	return failVal;

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def getFirstChildText(parent, tagName):
	elem = getFirstChild(parent, tagName);
	text = getElemText(elem);
	return text;

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def getFirstChildTextAsInt(parent, tagName, failVal):
	elem = getFirstChild(parent, tagName);
	val = getElemTextAsInt(elem, failVal);
	return val;

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def getAllChildrenTexts(parent, tagName):
	elems = getAllChildren(parent, tagName);
	texts = [];
	for elem in elems:
		text = getElemText(elem);
		texts.append(text);
	return texts;

